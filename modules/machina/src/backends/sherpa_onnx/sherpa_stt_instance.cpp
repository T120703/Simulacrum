#include "backends/sherpa_onnx/sherpa_stt_instance.hpp"
#include "sherpa-onnx/c-api/c-api.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::machina {
namespace {
namespace fs = std::filesystem;
struct RecognizerDeleter { void operator()(const SherpaOnnxOfflineRecognizer* p) const noexcept { if(p) SherpaOnnxDestroyOfflineRecognizer(p); } };
struct StreamDeleter { void operator()(const SherpaOnnxOfflineStream* p) const noexcept { if(p) SherpaOnnxDestroyOfflineStream(p); } };
struct ResultDeleter { void operator()(const SherpaOnnxOfflineRecognizerResult* p) const noexcept { if(p) SherpaOnnxDestroyOfflineRecognizerResult(p); } };
struct WaveDeleter { void operator()(const SherpaOnnxWave* p) const noexcept { if(p) SherpaOnnxFreeWave(p); } };
struct VadDeleter { void operator()(const SherpaOnnxVoiceActivityDetector* p) const noexcept { if(p) SherpaOnnxDestroyVoiceActivityDetector(p); } };
struct SegmentDeleter { void operator()(const SherpaOnnxSpeechSegment* p) const noexcept { if(p) SherpaOnnxDestroySpeechSegment(p); } };
std::string find_file(const std::string& dir,const std::string& token,const std::string& ext) {
    if (dir.empty()) return {};
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) return {};
    std::vector<std::string> found; for(fs::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)){
        std::error_code item_ec;if(!it->is_regular_file(item_ec)||item_ec)continue;
        if((ext.empty()||it->path().extension()==ext)&&(token.empty()||it->path().filename().string().find(token)!=std::string::npos))found.push_back(it->path().string());
    }
    std::sort(found.begin(),found.end());return found.empty()?std::string{}:found.front();
}
std::string trim(std::string s){size_t b=0;while(b<s.size()&&std::isspace(static_cast<unsigned char>(s[b])))++b;size_t e=s.size();while(e>b&&std::isspace(static_cast<unsigned char>(s[e-1])))--e;return s.substr(b,e-b);}
std::vector<float> resample(const float* in,size_t n,int32_t from,int32_t to){
    if (!in || !n || from <= 0 || to <= 0) return {};
    if (from == to) return {in, in + n};
    const double ratio=static_cast<double>(to)/from;const double length=std::round(static_cast<double>(n)*ratio);
    if(!std::isfinite(length)||length<1||length>static_cast<double>(std::numeric_limits<size_t>::max()))return {};
    const size_t out_n=static_cast<size_t>(length);std::vector<float> out(out_n);
    for(size_t i=0;i<out_n;++i){const double pos=static_cast<double>(i)/ratio;const size_t a=std::min(static_cast<size_t>(pos),n-1),b=std::min(a+1,n-1);const float f=static_cast<float>(pos-static_cast<double>(a));out[i]=in[a]*(1-f)+in[b]*f;}return out;
}
class SherpaSttInstance final:public IModelInstance{
public:
 SherpaSttInstance(std::unique_ptr<const SherpaOnnxOfflineRecognizer,RecognizerDeleter> r,std::string id,std::string vad,std::string provider):recognizer_(std::move(r)),id_(std::move(id)),vad_path_(std::move(vad)),provider_(std::move(provider)){}
 Modality modality()const override{return Modality::Stt;} std::string backend_name()const override{return "sherpa_onnx";} std::string model_id()const override{return id_;}
 ModelCapabilities capabilities()const override{ModelCapabilities c;c.streaming_output=true;return c;}
 OperationStatus execute(const PreparedRequest& req,IEventSink& sink,std::string& error)override{
  if(!recognizer_){error="Sherpa STT recognizer is not ready";return OperationStatus::ErrorNotReady;}if(req.is_aborted()||sink.is_aborted())return OperationStatus::Success;
  const auto* input=std::get_if<AudioInput>(&req.input);if(!input){error="STT requires AudioInput";return OperationStatus::ErrorInvalidInput;}
  std::unique_ptr<const SherpaOnnxWave,WaveDeleter> wave;const float* samples=nullptr;size_t count=0;int32_t rate=16000;
  if(!input->audio.empty()){samples=input->audio.samples.data();count=input->audio.samples.size();rate=input->audio.sample_rate;}
  else if(!input->wav_path.empty()){
   if(input->wav_path.find('\0')!=std::string::npos){error="wav_path contains NUL";return OperationStatus::ErrorInvalidInput;}
   std::error_code ec;if(!fs::is_regular_file(input->wav_path,ec)||ec)return OperationStatus::ErrorInvalidInput;
   wave.reset(SherpaOnnxReadWave(input->wav_path.c_str()));if(!wave||!wave->samples||wave->num_samples<=0){error="Unable to read WAV: "+input->wav_path;return OperationStatus::ErrorInvalidInput;}
   samples=wave->samples;count=static_cast<size_t>(wave->num_samples);rate=wave->sample_rate;
  }else{error="STT audio input is empty";return OperationStatus::ErrorInvalidInput;}
  if(rate<=0||count>static_cast<size_t>(std::numeric_limits<int32_t>::max())){error="STT audio sample rate/count is out of range";return OperationStatus::ErrorInvalidInput;}
  const double duration=static_cast<double>(count)/rate;
  auto decode=[&](const float* pcm,size_t n,int32_t sr,std::string& text)->OperationStatus{
   if(n>static_cast<size_t>(std::numeric_limits<int32_t>::max())){error="STT segment is too large";return OperationStatus::ErrorInvalidInput;}
   std::unique_ptr<const SherpaOnnxOfflineStream,StreamDeleter> stream(SherpaOnnxCreateOfflineStream(recognizer_.get()));
   if(!stream){error="Unable to create Sherpa offline stream";return OperationStatus::ErrorInternal;}
   SherpaOnnxAcceptWaveformOffline(stream.get(),sr,pcm,static_cast<int32_t>(n));SherpaOnnxDecodeOfflineStream(recognizer_.get(),stream.get());
   std::unique_ptr<const SherpaOnnxOfflineRecognizerResult,ResultDeleter> result(SherpaOnnxGetOfflineStreamResult(stream.get()));
   if(!result){error="Unable to retrieve Sherpa recognition result";return OperationStatus::ErrorInternal;}
   text=result->text?trim(result->text):std::string{};return OperationStatus::Success;
  };
  auto emit=[&](double begin,double end,const std::string& text){if(text.empty())return true;GenerateEvent event;event.kind=EventKind::Segment;event.modality=Modality::Stt;event.request_id=req.request_id;event.batch_index=req.batch_index;event.payload=SegmentData{begin,end,text};if(!sink.emit(event))return false;event.kind=EventKind::TextDelta;event.payload=TextDeltaData{text,-1};return sink.emit(event);};
  const auto& params=req.model_config.stt_params();
  if(params.enable_vad&&!vad_path_.empty()){
   std::error_code ec;if(!fs::is_regular_file(vad_path_,ec)||ec){error="Silero VAD model missing: "+vad_path_;return OperationStatus::ErrorModelNotFound;}
   auto pcm=resample(samples,count,rate,16000);if(pcm.empty()){error="Unable to resample STT input for VAD";return OperationStatus::ErrorInvalidInput;}
   SherpaOnnxVadModelConfig cfg{};cfg.silero_vad.model=vad_path_.c_str();cfg.silero_vad.threshold=params.vad_threshold;cfg.silero_vad.min_silence_duration=.5f;cfg.silero_vad.min_speech_duration=.25f;cfg.silero_vad.max_speech_duration=28.f;cfg.silero_vad.window_size=512;cfg.sample_rate=16000;cfg.num_threads=1;cfg.provider=provider_.c_str();
   std::unique_ptr<const SherpaOnnxVoiceActivityDetector,VadDeleter> vad(SherpaOnnxCreateVoiceActivityDetector(&cfg,60.f));if(!vad){error="Unable to create Silero VAD";return OperationStatus::ErrorModelLoadFailed;}
   for(size_t off=0;off<pcm.size();off+=512){if(req.is_aborted()||sink.is_aborted())return OperationStatus::Success;const size_t n=std::min<size_t>(512,pcm.size()-off);SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad.get(),pcm.data()+off,static_cast<int32_t>(n));}
   SherpaOnnxVoiceActivityDetectorFlush(vad.get());
   while(!SherpaOnnxVoiceActivityDetectorEmpty(vad.get())){if(req.is_aborted()||sink.is_aborted())return OperationStatus::Success;std::unique_ptr<const SherpaOnnxSpeechSegment,SegmentDeleter> seg(SherpaOnnxVoiceActivityDetectorFront(vad.get()));SherpaOnnxVoiceActivityDetectorPop(vad.get());if(!seg||!seg->samples||seg->n<=0)continue;std::string text;auto status=decode(seg->samples,static_cast<size_t>(seg->n),16000,text);if(status!=OperationStatus::Success)return status;if(!emit(static_cast<double>(seg->start)/16000.,static_cast<double>(seg->start+seg->n)/16000.,text))return OperationStatus::Success;}
  }else{std::string text;auto status=decode(samples,count,rate,text);if(status!=OperationStatus::Success)return status;if(!emit(0,duration,text))return OperationStatus::Success;}
  GenerateMetrics metrics;metrics.audio_duration_sec=duration;GenerateEvent event;event.kind=EventKind::Metrics;event.modality=Modality::Stt;event.request_id=req.request_id;event.batch_index=req.batch_index;event.payload=metrics;sink.emit(event);return OperationStatus::Success;
 }
private:std::unique_ptr<const SherpaOnnxOfflineRecognizer,RecognizerDeleter> recognizer_;std::string id_,vad_path_,provider_;
};
}
Result<std::unique_ptr<IModelInstance>> create_sherpa_stt_instance(const ModelConfig& cfg,const SherpaSttOptions& opts,bool verbose){
 std::string dir=opts.model_dir,encoder=opts.encoder_path,decoder=opts.decoder_path,joiner=opts.joiner_path,tokens=opts.tokens_path;std::error_code ec;
 if(!cfg.path.empty()){if(fs::is_directory(cfg.path,ec)){if(dir.empty())dir=cfg.path;}else if(fs::is_regular_file(cfg.path,ec)){if(encoder.empty())encoder=cfg.path;if(dir.empty())dir=fs::path(cfg.path).parent_path().string();}else if(encoder.empty()&&dir.empty())return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"STT model path not found: "+cfg.path);}
 if(tokens.empty())tokens=find_file(dir,"tokens",".txt");
 if(opts.model_type=="whisper"){if(encoder.empty())encoder=find_file(dir,"encoder",".onnx");if(decoder.empty())decoder=find_file(dir,"decoder",".onnx");}
 else if(opts.model_type=="transducer"){if(encoder.empty())encoder=find_file(dir,"encoder",".onnx");if(decoder.empty())decoder=find_file(dir,"decoder",".onnx");if(joiner.empty())joiner=find_file(dir,"joiner",".onnx");}
 else if(opts.model_type=="paraformer"||opts.model_type=="sense_voice"){if(encoder.empty())encoder=find_file(dir,"model",".onnx");}
 else return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorInvalidConfig,"Unknown Sherpa STT model type: "+opts.model_type);
 auto missing=[&](const std::string& p){std::error_code e;return p.empty()||!fs::is_regular_file(p,e)||static_cast<bool>(e);};
 if(missing(tokens))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"STT tokens file not found: "+tokens);
 if(missing(encoder))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"STT ONNX model not found: "+encoder);
 const auto& p=cfg.stt_params();if(p.enable_vad&&!opts.vad_model_path.empty()&&missing(opts.vad_model_path))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"VAD model not found: "+opts.vad_model_path);
 const int32_t threads=cfg.threads>0?cfg.threads:4;const std::string language=p.language=="auto"?"":p.language;const std::string task=p.task.empty()?"transcribe":p.task;const std::string method=p.decoding_method.empty()?"greedy_search":p.decoding_method;
 SherpaOnnxOfflineRecognizerConfig c{};c.feat_config.sample_rate=16000;c.feat_config.feature_dim=80;c.model_config.tokens=tokens.c_str();c.model_config.num_threads=std::max(1,threads);c.model_config.provider=opts.provider.c_str();c.model_config.debug=verbose?1:0;
 if(opts.model_type=="whisper"){if(missing(decoder))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"Whisper decoder not found: "+decoder);c.model_config.whisper.encoder=encoder.c_str();c.model_config.whisper.decoder=decoder.c_str();c.model_config.whisper.language=language.c_str();c.model_config.whisper.task=task.c_str();c.model_config.whisper.tail_paddings=-1;}
 else if(opts.model_type=="transducer"){if(missing(decoder)||missing(joiner))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"Transducer decoder/joiner not found");c.model_config.transducer.encoder=encoder.c_str();c.model_config.transducer.decoder=decoder.c_str();c.model_config.transducer.joiner=joiner.c_str();}
 else if(opts.model_type=="paraformer")c.model_config.paraformer.model=encoder.c_str();else{c.model_config.sense_voice.model=encoder.c_str();c.model_config.sense_voice.language=language.c_str();c.model_config.sense_voice.use_itn=1;}
 c.decoding_method=method.c_str();c.max_active_paths=std::max(1,p.max_active_paths);
 std::unique_ptr<const SherpaOnnxOfflineRecognizer,RecognizerDeleter> rec(SherpaOnnxCreateOfflineRecognizer(&c));if(!rec)return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelLoadFailed,"SherpaOnnxCreateOfflineRecognizer failed: "+cfg.path);
 return Result<std::unique_ptr<IModelInstance>>::success(std::make_unique<SherpaSttInstance>(std::move(rec),cfg.path,opts.vad_model_path,opts.provider));
}
} // namespace simulacrum::machina
