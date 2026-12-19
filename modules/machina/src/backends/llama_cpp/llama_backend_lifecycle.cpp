#include "backends/llama_cpp/llama_backend_lifecycle.hpp"

#include "ggml-backend.h"
#include "llama.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <unordered_set>

namespace simulacrum::machina {
namespace {
std::recursive_mutex lifecycle_mutex;
bool backend_initialized = false;
size_t client_count = 0;
void silent_log(enum ggml_log_level, const char*, void*) {}
bool read_string(OptionView opts,const char* key,const std::string& fallback,std::string& out,std::string& error){const auto* v=opts.find(key);if(!v){out=fallback;return true;}const auto* s=std::get_if<std::string>(v);if(!s||s->find('\0')!=std::string::npos){error=std::string("llama_cpp global option '")+key+"' must be a string without NUL";return false;}out=*s;return true;}
bool read_bool(OptionView opts,const char* key,bool fallback,bool& out,std::string& error){const auto* v=opts.find(key);if(!v){out=fallback;return true;}const auto* b=std::get_if<bool>(v);if(!b){error=std::string("llama_cpp global option '")+key+"' must be a boolean";return false;}out=*b;return true;}
}
OperationStatus parse_llama_global_options(OptionView opts,LlamaGlobalOptions& out,std::string& error){static const std::unordered_set<std::string> allowed{"plugins_path","load_mode","lazy_mode","enable_npu"};if(const auto* raw=opts.raw())for(const auto& kv:*raw)if(!allowed.count(kv.first)){error="Unknown llama_cpp global option: '"+kv.first+"'";return OperationStatus::ErrorInvalidConfig;}if(!read_string(opts,"plugins_path","",out.plugins_path,error)||!read_string(opts,"load_mode","auto",out.load_mode,error)||!read_string(opts,"lazy_mode","auto",out.lazy_mode,error)||!read_bool(opts,"enable_npu",true,out.enable_npu,error))return OperationStatus::ErrorInvalidConfig;if(out.load_mode!="auto"&&out.load_mode!="none"&&out.load_mode!="mmap"&&out.load_mode!="mlock"&&out.load_mode!="mmap+mlock"&&out.load_mode!="dio"){error="llama_cpp.load_mode is invalid";return OperationStatus::ErrorInvalidConfig;}if(out.lazy_mode!="off"&&out.lazy_mode!="auto"&&out.lazy_mode!="on"){error="llama_cpp.lazy_mode is invalid";return OperationStatus::ErrorInvalidConfig;}return OperationStatus::Success;}
void LlamaBackendLifecycle::retain(const LlamaGlobalOptions& opts,bool verbose){std::lock_guard<std::recursive_mutex> lock(lifecycle_mutex);if(backend_initialized){++client_count;set_verbose(verbose);return;}if(!opts.plugins_path.empty()){
#if defined(_WIN32)
_putenv_s("GGML_BACKEND_PATH",opts.plugins_path.c_str());
#else
setenv("GGML_BACKEND_PATH",opts.plugins_path.c_str(),1);
#endif
}llama_backend_init();ggml_backend_load_all();backend_initialized=true;client_count=1;set_verbose(verbose);}
void LlamaBackendLifecycle::release(){std::lock_guard<std::recursive_mutex> lock(lifecycle_mutex);if(client_count)--client_count;if(!client_count&&backend_initialized){llama_backend_free();backend_initialized=false;}}
void LlamaBackendLifecycle::set_verbose(bool enable){std::lock_guard<std::recursive_mutex> lock(lifecycle_mutex);llama_log_set(enable?nullptr:silent_log,nullptr);}
bool LlamaBackendLifecycle::is_initialized(){std::lock_guard<std::recursive_mutex> lock(lifecycle_mutex);return backend_initialized;}
std::vector<std::string> LlamaBackendLifecycle::available_devices(){std::lock_guard<std::recursive_mutex> lock(lifecycle_mutex);std::vector<std::string> devices;if(!backend_initialized)return devices;const size_t count=ggml_backend_dev_count();devices.reserve(count);for(size_t i=0;i<count;++i){const char* name=ggml_backend_dev_name(ggml_backend_dev_get(i));if(name&&*name)devices.emplace_back(name);}return devices;}
bool LlamaBackendLifecycle::is_npu_available(){for(auto device:available_devices()){std::transform(device.begin(),device.end(),device.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});if(device.find("rocket")!=std::string::npos)return true;}return false;}
} // namespace simulacrum::machina
