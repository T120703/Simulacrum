#include "orchestra/driver_registry.hpp"
#ifdef MACHINA_HAS_LLAMA_CPP
#include "backends/llama_cpp/llama_driver.hpp"
#endif
#ifdef MACHINA_HAS_OPEN_RKNPU2
#include "backends/open_rknpu2/open_rknpu2_driver.hpp"
#endif
#ifdef MACHINA_HAS_SHERPA_ONNX
#include "backends/sherpa_onnx/sherpa_driver.hpp"
#endif
#ifdef MACHINA_HAS_OPENAI_API
#include "backends/openai_api/openai_api_driver.hpp"
#endif
#include <utility>
namespace simulacrum::machina {
void DriverRegistry::register_builtin_drivers(){
#ifdef MACHINA_HAS_LLAMA_CPP
register_driver(std::make_shared<LlamaDriver>());
#endif
#ifdef MACHINA_HAS_OPEN_RKNPU2
register_driver(std::make_shared<OpenRknpu2Driver>());
#endif
#ifdef MACHINA_HAS_SHERPA_ONNX
register_driver(std::make_shared<SherpaDriver>());
#endif
#ifdef MACHINA_HAS_OPENAI_API
register_driver(std::make_shared<OpenAiApiDriver>());
#endif
}
void DriverRegistry::register_driver(std::shared_ptr<IBackendDriver>d){if(!d)return;std::shared_lock<std::shared_mutex> life(lifecycle_mutex_);auto e=std::make_shared<Entry>();e->driver=std::move(d);auto n=e->driver->name();std::lock_guard<std::mutex>l(mutex_);if(!shutdown_)drivers_[n]=std::move(e);}
std::string DriverRegistry::resolve_backend_name(Modality m,const std::string&r,const MachinaConfig&c){if(!r.empty()&&r!="auto")return r;switch(m){case Modality::Llm:return c.default_backends.llm;case Modality::Embedding:return c.default_backends.embedding;case Modality::Stt:return c.default_backends.stt;case Modality::Tts:return c.default_backends.tts;case Modality::Auto:return c.default_backends.llm;}return c.default_backends.llm;}
Result<std::shared_ptr<IBackendDriver>> DriverRegistry::resolve(Modality m,const std::string&r,const MachinaConfig&c){auto n=resolve_backend_name(m,r,c);std::shared_lock<std::shared_mutex>life(lifecycle_mutex_);std::shared_ptr<Entry>e;{std::lock_guard<std::mutex>l(mutex_);auto i=drivers_.find(n);if(shutdown_)return Result<std::shared_ptr<IBackendDriver>>::error(OperationStatus::ErrorShutdown,"DriverRegistry telah di-shutdown");if(i==drivers_.end()||!i->second||!i->second->driver)return Result<std::shared_ptr<IBackendDriver>>::error(OperationStatus::ErrorBackendNotAvailable,"Backend '"+n+"' tidak tersedia atau tidak diaktifkan saat kompilasi");e=i->second;}std::lock_guard<std::mutex>il(e->init_mutex);if(!e->driver->supports(m))return Result<std::shared_ptr<IBackendDriver>>::error(OperationStatus::ErrorUnsupportedModality,"Backend '"+n+"' tidak mendukung modalitas '"+modality_name(m)+"'");if(!e->initialized){std::string error;auto s=e->driver->initialize(c.backend_options(e->driver->name()),c.verbose,error);if(s!=OperationStatus::Success)return Result<std::shared_ptr<IBackendDriver>>::error(s,error.empty()?"Gagal inisialisasi backend '"+n+"'":std::move(error));e->initialized=true;}return Result<std::shared_ptr<IBackendDriver>>::success(e->driver);}
void DriverRegistry::update_config(const MachinaConfig&c){std::shared_lock<std::shared_mutex>life(lifecycle_mutex_);std::vector<std::shared_ptr<Entry>>v;{std::lock_guard<std::mutex>l(mutex_);for(auto&x:drivers_)if(x.second)v.push_back(x.second);}for(auto&e:v){std::lock_guard<std::mutex>l(e->init_mutex);if(e->initialized&&e->driver)e->driver->update_options(c.backend_options(e->driver->name()),c.verbose);}}
void DriverRegistry::shutdown_all(){std::unique_lock<std::shared_mutex>life(lifecycle_mutex_);std::vector<std::shared_ptr<Entry>>v;{std::lock_guard<std::mutex>l(mutex_);if(shutdown_)return;shutdown_=true;for(auto&x:drivers_)if(x.second)v.push_back(x.second);drivers_.clear();}for(auto&e:v){std::lock_guard<std::mutex>l(e->init_mutex);if(e->initialized&&e->driver){e->driver->shutdown();e->initialized=false;}}}
} // namespace simulacrum::machina
