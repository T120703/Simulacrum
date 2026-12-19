#include "backends/sherpa_onnx/sherpa_driver.hpp"
#include "backends/sherpa_onnx/sherpa_stt_instance.hpp"
#include "backends/sherpa_onnx/sherpa_tts_instance.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>

namespace simulacrum::machina {
namespace {
bool read_string(OptionView o,const char* key,const std::string& fallback,std::string& out,std::string& error){
 const auto* v=o.find(key);if(!v){out=fallback;return true;}const auto* s=std::get_if<std::string>(v);if(!s||s->find('\0')!=std::string::npos){error=std::string("sherpa_onnx option '")+key+"' must be a string without NUL";return false;}out=*s;return true;
}
bool read_float(OptionView o,const char* key,float fallback,float& out,std::string& error){
 const auto* v=o.find(key);if(!v){out=fallback;return true;}double d;
 if(const auto* p=std::get_if<double>(v))d=*p;else if(const auto* p=std::get_if<int64_t>(v))d=static_cast<double>(*p);else{error=std::string("sherpa_onnx option '")+key+"' must be numeric";return false;}
 if(!std::isfinite(d)||d>std::numeric_limits<float>::max()||d<-std::numeric_limits<float>::max()){error=std::string("sherpa_onnx option '")+key+"' is outside float range";return false;}out=static_cast<float>(d);return true;
}
OperationStatus parse_stt(OptionView o,const std::string& provider,SherpaSttOptions& x,std::string& e){
 static const std::unordered_set<std::string> allowed{"model_type","model_dir","encoder_path","decoder_path","joiner_path","tokens_path","vad_model_path","provider"};
 if(const auto* raw=o.raw())for(const auto& p:*raw)if(!allowed.count(p.first)){e="Unknown sherpa_onnx STT option: '"+p.first+"'";return OperationStatus::ErrorInvalidConfig;}
 if(!read_string(o,"model_type","whisper",x.model_type,e)||!read_string(o,"model_dir",{},x.model_dir,e)||!read_string(o,"encoder_path",{},x.encoder_path,e)||!read_string(o,"decoder_path",{},x.decoder_path,e)||!read_string(o,"joiner_path",{},x.joiner_path,e)||!read_string(o,"tokens_path",{},x.tokens_path,e)||!read_string(o,"vad_model_path",{},x.vad_model_path,e)||!read_string(o,"provider",provider,x.provider,e))return OperationStatus::ErrorInvalidConfig;
 if(x.model_type!="whisper"&&x.model_type!="transducer"&&x.model_type!="paraformer"&&x.model_type!="sense_voice"){e="STT model_type must be whisper, transducer, paraformer, or sense_voice";return OperationStatus::ErrorInvalidConfig;}
 if(x.provider.empty()){e="sherpa_onnx.provider must not be empty";return OperationStatus::ErrorInvalidConfig;}return OperationStatus::Success;
}
OperationStatus parse_tts(OptionView o,const std::string& provider,SherpaTtsOptions& x,std::string& e){
 static const std::unordered_set<std::string> allowed{"model_type","tokens_path","lexicon_path","data_dir","voices_path","vocoder_path","noise_scale","noise_scale_w","length_scale","provider"};
 if(const auto* raw=o.raw())for(const auto& p:*raw)if(!allowed.count(p.first)){e="Unknown sherpa_onnx TTS option: '"+p.first+"'";return OperationStatus::ErrorInvalidConfig;}
 if(!read_string(o,"model_type","vits",x.model_type,e)||!read_string(o,"tokens_path",{},x.tokens_path,e)||!read_string(o,"lexicon_path",{},x.lexicon_path,e)||!read_string(o,"data_dir",{},x.data_dir,e)||!read_string(o,"voices_path",{},x.voices_path,e)||!read_string(o,"vocoder_path",{},x.vocoder_path,e)||!read_float(o,"noise_scale",.667f,x.noise_scale,e)||!read_float(o,"noise_scale_w",.8f,x.noise_scale_w,e)||!read_float(o,"length_scale",1.f,x.length_scale,e)||!read_string(o,"provider",provider,x.provider,e))return OperationStatus::ErrorInvalidConfig;
 if(x.model_type!="vits"&&x.model_type!="kokoro"&&x.model_type!="matcha"){e="TTS model_type must be vits, kokoro, or matcha";return OperationStatus::ErrorInvalidConfig;}
 if(x.tokens_path.empty()){e="sherpa_onnx.tokens_path is required for TTS";return OperationStatus::ErrorInvalidConfig;}if(x.model_type=="kokoro"&&x.voices_path.empty()){e="sherpa_onnx.voices_path is required for Kokoro";return OperationStatus::ErrorInvalidConfig;}if(x.model_type=="matcha"&&x.vocoder_path.empty()){e="sherpa_onnx.vocoder_path is required for Matcha";return OperationStatus::ErrorInvalidConfig;}
 if(x.noise_scale<0||x.noise_scale_w<0||x.length_scale<=0){e="TTS noise scales must be >= 0 and length_scale > 0";return OperationStatus::ErrorInvalidConfig;}if(x.provider.empty()){e="sherpa_onnx.provider must not be empty";return OperationStatus::ErrorInvalidConfig;}return OperationStatus::Success;
}
}
OperationStatus SherpaDriver::initialize(OptionView options,bool verbose,std::string& error){std::string provider;if(!read_string(options,"provider","cpu",provider,error)||provider.empty()){if(error.empty())error="sherpa_onnx global provider must not be empty";return OperationStatus::ErrorInvalidConfig;}std::lock_guard<std::mutex> lock(mutex_);default_provider_=std::move(provider);verbose_=verbose;initialized_=true;return OperationStatus::Success;}
void SherpaDriver::update_options(OptionView options,bool verbose){std::string provider,error;if(!read_string(options,"provider","cpu",provider,error)||provider.empty())provider="cpu";std::lock_guard<std::mutex> lock(mutex_);default_provider_=std::move(provider);verbose_=verbose;}
void SherpaDriver::shutdown(){std::lock_guard<std::mutex> lock(mutex_);initialized_=false;}
OperationStatus SherpaDriver::validate_model_options(Modality modality,OptionView options,std::string& error)const{
 std::string provider;{std::lock_guard<std::mutex> lock(mutex_);provider=default_provider_;}
 if(modality==Modality::Stt){SherpaSttOptions parsed;return parse_stt(options,provider,parsed,error);}if(modality==Modality::Tts){SherpaTtsOptions parsed;return parse_tts(options,provider,parsed,error);}error="sherpa_onnx supports only STT and TTS";return OperationStatus::ErrorUnsupportedModality;
}
Result<std::unique_ptr<IModelInstance>> SherpaDriver::load_model(const ModelConfig& cfg,OptionView options,const MachinaConfig& env){
 bool verbose;std::string provider;{std::lock_guard<std::mutex> lock(mutex_);if(!initialized_)return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorNotReady,"sherpa_onnx driver is not initialized");verbose=verbose_;provider=default_provider_;}
 const std::string env_provider=env.backend_options("sherpa_onnx").get_string("provider","");if(!env_provider.empty())provider=env_provider;
 std::string error;if(cfg.modality==Modality::Stt){SherpaSttOptions parsed;auto s=parse_stt(options,provider,parsed,error);if(s!=OperationStatus::Success)return Result<std::unique_ptr<IModelInstance>>::error(s,std::move(error));return create_sherpa_stt_instance(cfg,parsed,verbose);}
 if(cfg.modality==Modality::Tts){SherpaTtsOptions parsed;auto s=parse_tts(options,provider,parsed,error);if(s!=OperationStatus::Success)return Result<std::unique_ptr<IModelInstance>>::error(s,std::move(error));return create_sherpa_tts_instance(cfg,parsed,verbose);}
 return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorUnsupportedModality,"sherpa_onnx supports only STT and TTS");
}
} // namespace simulacrum::machina
