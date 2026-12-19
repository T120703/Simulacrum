#include "backends/sherpa_onnx/sherpa_tts_instance.hpp"
#include "sherpa-onnx/c-api/c-api.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace simulacrum::machina {
namespace {
namespace fs=std::filesystem;
struct TtsDeleter{void operator()(const SherpaOnnxOfflineTts* p)const noexcept{if(p)SherpaOnnxDestroyOfflineTts(p);}};
struct AudioDeleter{void operator()(const SherpaOnnxGeneratedAudio* p)const noexcept{if(p)SherpaOnnxDestroyOfflineTtsGeneratedAudio(p);}};
struct CallbackContext{const PreparedRequest* request=nullptr;IEventSink* sink=nullptr;int32_t rate=22050;bool stopped=false;bool emitted=false;};
int32_t stream_callback(const float* samples,int32_t n,void* opaque) noexcept{
 auto* c=static_cast<CallbackContext*>(opaque);if(!c||!c->request||!c->sink)return 0;
 if(c->request->is_aborted()||c->sink->is_aborted()){c->stopped=true;return 0;}
 if(!samples||n<=0)return 1;
 try{GenerateEvent e;e.kind=EventKind::AudioChunk;e.modality=Modality::Tts;e.request_id=c->request->request_id;e.batch_index=c->request->batch_index;e.payload=AudioChunkData{samples,static_cast<size_t>(n),c->rate};if(!c->sink->emit(e)){c->stopped=true;return 0;}c->emitted=true;return 1;}catch(...){c->stopped=true;return 0;}
}
class SherpaTtsInstance final:public IModelInstance{
public:
 SherpaTtsInstance(std::unique_ptr<const SherpaOnnxOfflineTts,TtsDeleter> t,std::string id,int32_t rate):tts_(std::move(t)),id_(std::move(id)),rate_(rate){}
 Modality modality()const override{return Modality::Tts;}std::string backend_name()const override{return "sherpa_onnx";}std::string model_id()const override{return id_;}
 ModelCapabilities capabilities()const override{ModelCapabilities c;c.streaming_output=true;return c;}
 OperationStatus execute(const PreparedRequest& req,IEventSink& sink,std::string& error)override{
  if(!tts_){error="Sherpa TTS instance is not ready";return OperationStatus::ErrorNotReady;}if(req.is_aborted()||sink.is_aborted())return OperationStatus::Success;
  const auto* text_input=std::get_if<TextInput>(&req.input);if(!text_input){error="TTS requires TextInput";return OperationStatus::ErrorInvalidInput;}
  const std::string text=text_input->render();if(text.empty()||text.find('\0')!=std::string::npos){error="TTS text must be non-empty and contain no NUL";return OperationStatus::ErrorInvalidInput;}
  const auto& params=req.model_config.tts_params();const int32_t speaker=req.options.speaker_id.value_or(params.default_speaker_id);const float speed=req.options.speed.value_or(params.default_speed);
  if(!std::isfinite(speed)||speed<=0){error="TTS speed must be finite and > 0";return OperationStatus::ErrorInvalidInput;}
  CallbackContext context{&req,&sink,rate_>0?rate_:22050,false};
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
  std::unique_ptr<const SherpaOnnxGeneratedAudio,AudioDeleter> generated(SherpaOnnxOfflineTtsGenerateWithCallbackWithArg(tts_.get(),text.c_str(),speaker,speed,stream_callback,&context));
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
  if(context.stopped||req.is_aborted()||sink.is_aborted())return OperationStatus::Success;
  if(!generated||!generated->samples||generated->n<=0){error="Sherpa TTS returned no audio";return OperationStatus::ErrorInternal;}
  // Some Sherpa builds do not invoke the progress callback; deliver the final buffer in that case.
  if(!context.emitted){GenerateEvent e;e.kind=EventKind::AudioChunk;e.modality=Modality::Tts;e.request_id=req.request_id;e.batch_index=req.batch_index;const int32_t sr=generated->sample_rate>0?generated->sample_rate:context.rate;e.payload=AudioChunkData{generated->samples,static_cast<size_t>(generated->n),sr};sink.emit(e);}
  return OperationStatus::Success;
 }
private:std::unique_ptr<const SherpaOnnxOfflineTts,TtsDeleter> tts_;std::string id_;int32_t rate_=22050;
};
}
Result<std::unique_ptr<IModelInstance>> create_sherpa_tts_instance(const ModelConfig& cfg,const SherpaTtsOptions& opts,bool verbose){
 auto regular=[](const std::string& path){std::error_code ec;return !path.empty()&&fs::is_regular_file(path,ec)&&!ec;};
 if(!regular(cfg.path))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"TTS ONNX model not found: "+cfg.path);
 if(!regular(opts.tokens_path))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"TTS tokens file not found: "+opts.tokens_path);
 if(opts.model_type=="kokoro"&&!regular(opts.voices_path))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"Kokoro voices file not found: "+opts.voices_path);
 if(opts.model_type=="matcha"&&!regular(opts.vocoder_path))return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound,"Matcha vocoder file not found: "+opts.vocoder_path);
 SherpaOnnxOfflineTtsConfig c{};c.model.num_threads=std::max(1,cfg.threads>0?cfg.threads:2);c.model.provider=opts.provider.c_str();c.model.debug=verbose?1:0;c.max_num_sentences=1;
 if(opts.model_type=="vits"){c.model.vits.model=cfg.path.c_str();c.model.vits.tokens=opts.tokens_path.c_str();c.model.vits.lexicon=opts.lexicon_path.c_str();c.model.vits.data_dir=opts.data_dir.c_str();c.model.vits.noise_scale=opts.noise_scale;c.model.vits.noise_scale_w=opts.noise_scale_w;c.model.vits.length_scale=opts.length_scale;}
 else if(opts.model_type=="kokoro"){c.model.kokoro.model=cfg.path.c_str();c.model.kokoro.voices=opts.voices_path.c_str();c.model.kokoro.tokens=opts.tokens_path.c_str();c.model.kokoro.data_dir=opts.data_dir.c_str();c.model.kokoro.lexicon=opts.lexicon_path.c_str();c.model.kokoro.length_scale=opts.length_scale;}
 else if(opts.model_type=="matcha"){c.model.matcha.acoustic_model=cfg.path.c_str();c.model.matcha.vocoder=opts.vocoder_path.c_str();c.model.matcha.tokens=opts.tokens_path.c_str();c.model.matcha.lexicon=opts.lexicon_path.c_str();c.model.matcha.data_dir=opts.data_dir.c_str();c.model.matcha.noise_scale=opts.noise_scale;c.model.matcha.length_scale=opts.length_scale;}
 else return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorInvalidConfig,"Unknown Sherpa TTS model type: "+opts.model_type);
 std::unique_ptr<const SherpaOnnxOfflineTts,TtsDeleter> tts(SherpaOnnxCreateOfflineTts(&c));if(!tts)return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelLoadFailed,"SherpaOnnxCreateOfflineTts failed: "+cfg.path);
 const int32_t rate=SherpaOnnxOfflineTtsSampleRate(tts.get());return Result<std::unique_ptr<IModelInstance>>::success(std::make_unique<SherpaTtsInstance>(std::move(tts),cfg.path,rate));
}
} // namespace simulacrum::machina
