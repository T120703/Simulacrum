#include "memoria/vector_index/vector_store_manager.hpp"
#include "memoria/common/math_utils.hpp"
#include "vector_codec.hpp"
#include <algorithm>
#include <functional>
#include <vector>
#include <filesystem>
#include <list>
#include <mutex>
#include <unordered_map>
#include <atomic>

namespace simulacrum::memoria {
namespace {
struct Entry {std::string id,path;VectorStorageMode mode=VectorStorageMode::Disk;std::unique_ptr<VectorStore> store;size_t leases=0;bool pinned=false;std::list<std::string>::iterator lru;};
size_t estimate_open_ram(const VectorStoreConfig& cfg, const VectorStore& store) noexcept {
    const size_t actual = store.stats().estimated_ram_bytes;
    const int32_t dimension = cfg.dimension > 0 ? cfg.dimension : 768;
    const size_t initial_slots = cfg.max_entries ? std::min<size_t>(64, cfg.max_entries) : 64;
    const size_t per_entry = detail::sat_add(
        detail::bytes_per_slot_vector(dimension, cfg.precision), detail::kPerEntryIndexOverhead);
    const size_t base = cfg.storage_mode == VectorStorageMode::Disk
        ? detail::sat_add(detail::sat_mul(static_cast<size_t>(cfg.sqlite_cache_kb), 1024),
                          cfg.flush_threshold_bytes)
        : 4096;
    const size_t projected = std::min(cfg.max_ram_bytes,
                                      detail::sat_add(base, detail::sat_mul(initial_slots, per_entry)));
    return std::max(actual, projected);
}
}
class StoreLease::Impl {public:std::shared_ptr<Entry> entry;std::function<void()> release;~Impl(){if(release)release();}};
StoreLease::StoreLease(std::unique_ptr<Impl>p):impl_(std::move(p)){}StoreLease::~StoreLease()=default;StoreLease::StoreLease(StoreLease&&)noexcept=default;StoreLease&StoreLease::operator=(StoreLease&&)noexcept=default;VectorStore*StoreLease::get()const noexcept{return impl_&&impl_->entry?impl_->entry->store.get():nullptr;}
class VectorStoreManager::Impl {
public:
 ~Impl(){shutdown();}
 Result<void> configure(const VectorManagerConfig&c){if(!c.max_total_ram_bytes)return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"max_total_ram_bytes must be > 0");std::lock_guard<std::mutex>l(mu);if(!stores.empty())return Result<void>::error(MemoriaStatus::ErrorBusy,"Cannot reconfigure with active stores");cfg=c;shutdown_flag=false;return Result<void>::success();}
 VectorStoreConfig defaults()const{std::lock_guard<std::mutex>l(mu);return cfg.default_store_config;}
 Result<StoreLease> acquire(const std::string&id,const VectorStoreConfig&given){
  if(id.empty())return Result<StoreLease>::error(MemoriaStatus::ErrorInvalidConfig,"store_id must not be empty");
  VectorStoreConfig c=given;
  const bool mem=c.storage_mode==VectorStorageMode::EphemeralRam;
  if(mem&&!c.db_path.empty())return Result<StoreLease>::error(MemoriaStatus::ErrorInvalidConfig,"Ephemeral store db_path must be empty");
  if(!mem&&(c.db_path.empty()||!std::filesystem::path(c.db_path).is_absolute()))return Result<StoreLease>::error(MemoriaStatus::ErrorInvalidConfig,"Disk db_path must be absolute");
  const std::string path=mem?std::string():std::filesystem::path(c.db_path).lexically_normal().string();
  std::lock_guard<std::mutex>l(mu);
  if(shutdown_flag)return Result<StoreLease>::error(MemoriaStatus::ErrorShutdown,"Manager is shut down");
  auto it=stores.find(id);
  if(it!=stores.end()){
   if(it->second->path!=path)return Result<StoreLease>::error(MemoriaStatus::ErrorInvalidConfig,"Store id already bound to a different path");
   it->second->leases++;touch(it->second);return Result<StoreLease>::success(make_lease(it->second));
  }
  if(!mem&&paths.count(path))return Result<StoreLease>::error(MemoriaStatus::ErrorBusy,"Database path is already active");

  auto store=std::make_unique<VectorStore>();
  auto opened=store->open(c);
  if(!opened)return Result<StoreLease>::error(opened.status,opened.error_message);
  auto entry=std::make_shared<Entry>();
  entry->id=id;entry->path=path;entry->mode=c.storage_mode;entry->pinned=c.pinned_in_manager;
  entry->store=std::move(store);entry->leases=1;
  const size_t required_ram=estimate_open_ram(c,*entry->store);
  size_t remaining_ram=total_ram();
  std::vector<std::shared_ptr<Entry>> eviction_plan;
  for(auto candidate=lru.rbegin();detail::sat_add(remaining_ram,required_ram)>cfg.max_total_ram_bytes&&candidate!=lru.rend();++candidate){
   auto current=stores.find(*candidate);
   if(current==stores.end())continue;
   const auto& victim=current->second;
   if(victim->leases||victim->pinned||(victim->mode==VectorStorageMode::EphemeralRam&&!cfg.allow_ephemeral_evict))continue;
   eviction_plan.push_back(victim);
   const size_t victim_ram=victim->store->stats().estimated_ram_bytes;
   remaining_ram=remaining_ram>=victim_ram?remaining_ram-victim_ram:0;
  }
  if(detail::sat_add(remaining_ram,required_ram)>cfg.max_total_ram_bytes)
   return Result<StoreLease>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,"Cannot fit store within manager RAM budget");

  if(cfg.flush_on_evict){
   for(const auto& victim:eviction_plan){
    if(victim->mode!=VectorStorageMode::Disk)continue;
    auto flushed=victim->store->flush();
    if(!flushed)return Result<StoreLease>::error(flushed.status,flushed.error_message);
   }
  }
  for(const auto& victim:eviction_plan)erase(victim);
  lru.push_front(id);entry->lru=lru.begin();stores[id]=entry;
  if(!path.empty())paths[path]=id;
  return Result<StoreLease>::success(make_lease(entry));
 }
 Result<std::vector<StoreLease>> acquire_batch(const std::vector<StoreAcquireRequest>&requests){
  if(requests.empty())return Result<std::vector<StoreLease>>::success({});
  std::lock_guard<std::mutex>l(mu);
  if(shutdown_flag)return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorShutdown,"Manager is shut down");

  struct Prepared {std::string id,path;VectorStorageMode mode;std::shared_ptr<Entry> entry;bool is_new=false;};
  std::vector<Prepared> prepared;
  prepared.reserve(requests.size());
  std::unordered_map<std::string,size_t> request_ids;
  std::unordered_map<std::string,std::string> request_paths;
  request_ids.reserve(requests.size());
  request_paths.reserve(requests.size());
  size_t required_ram=0;

  for(const auto&request:requests){
   if(request.store_id.empty())return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorInvalidConfig,"store_id must not be empty");
   if(!request_ids.emplace(request.store_id,prepared.size()).second)
    return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorInvalidConfig,"Duplicate store id in batch: "+request.store_id);
   VectorStoreConfig config=request.config;
   const bool mem=config.storage_mode==VectorStorageMode::EphemeralRam;
   if(mem&&!config.db_path.empty())return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorInvalidConfig,"Ephemeral store db_path must be empty");
   if(!mem&&(config.db_path.empty()||!std::filesystem::path(config.db_path).is_absolute()))
    return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorInvalidConfig,"Disk db_path must be absolute");
   const std::string path=mem?std::string():std::filesystem::path(config.db_path).lexically_normal().string();
   if(!mem){
    auto [path_it,inserted]=request_paths.emplace(path,request.store_id);
    if(!inserted&&path_it->second!=request.store_id)
     return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorBusy,"Database path is duplicated in batch: "+path);
    auto active_path=paths.find(path);
    if(active_path!=paths.end()&&active_path->second!=request.store_id)
     return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorBusy,"Database path is already active");
   }
   auto active=stores.find(request.store_id);
   if(active!=stores.end()){
    if(active->second->path!=path)
     return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorInvalidConfig,"Store id already bound to a different path");
    prepared.push_back({request.store_id,path,config.storage_mode,active->second,false});
    continue;
   }
   if(!mem&&paths.count(path))return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorBusy,"Database path is already active");
   auto store=std::make_unique<VectorStore>();
   auto opened=store->open(config);
   if(!opened)return Result<std::vector<StoreLease>>::error(opened.status,opened.error_message);
   auto entry=std::make_shared<Entry>();
   entry->id=request.store_id;entry->path=path;entry->mode=config.storage_mode;
   entry->pinned=config.pinned_in_manager;entry->store=std::move(store);
   const size_t store_ram=estimate_open_ram(config,*entry->store);
   required_ram=detail::sat_add(required_ram,store_ram);
   prepared.push_back({request.store_id,path,config.storage_mode,std::move(entry),true});
  }

  size_t remaining_ram=total_ram();
  std::vector<std::shared_ptr<Entry>>eviction_plan;
  for(auto candidate=lru.rbegin();detail::sat_add(remaining_ram,required_ram)>cfg.max_total_ram_bytes&&candidate!=lru.rend();++candidate){
   if(request_ids.count(*candidate))continue;
   auto current=stores.find(*candidate);
   if(current==stores.end())continue;
   const auto&victim=current->second;
   if(victim->leases||victim->pinned||(victim->mode==VectorStorageMode::EphemeralRam&&!cfg.allow_ephemeral_evict))continue;
   eviction_plan.push_back(victim);
   const size_t victim_ram=victim->store->stats().estimated_ram_bytes;
   remaining_ram=remaining_ram>=victim_ram?remaining_ram-victim_ram:0;
  }
  if(detail::sat_add(remaining_ram,required_ram)>cfg.max_total_ram_bytes)
   return Result<std::vector<StoreLease>>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,"Cannot fit batch within manager RAM budget");

  if(cfg.flush_on_evict){
   for(const auto&victim:eviction_plan){
    if(victim->mode!=VectorStorageMode::Disk)continue;
    auto flushed=victim->store->flush();
    if(!flushed)return Result<std::vector<StoreLease>>::error(flushed.status,flushed.error_message);
   }
  }
  for(const auto&victim:eviction_plan)erase(victim);

  std::vector<StoreLease>leases;
  leases.reserve(prepared.size());
  for(auto&item:prepared){
   if(item.is_new){
    item.entry->leases=1;
    lru.push_front(item.id);item.entry->lru=lru.begin();stores[item.id]=item.entry;
    if(!item.path.empty())paths[item.path]=item.id;
   }else{
    ++item.entry->leases;
    touch(item.entry);
   }
   leases.push_back(make_lease(item.entry));
  }
  return Result<std::vector<StoreLease>>::success(std::move(leases));
 }
 Result<void> pin(const std::string&id,bool value){std::lock_guard<std::mutex>l(mu);auto i=stores.find(id);if(i==stores.end())return Result<void>::error(MemoriaStatus::ErrorNotFound,"Store not active: "+id);i->second->pinned=value;return Result<void>::success();}
 bool pinned(const std::string&id)const{std::lock_guard<std::mutex>l(mu);auto i=stores.find(id);return i!=stores.end()&&i->second->pinned;}
 Result<void> flush(const std::string&id){std::shared_ptr<Entry>e;{std::lock_guard<std::mutex>l(mu);auto i=stores.find(id);if(i==stores.end())return Result<void>::error(MemoriaStatus::ErrorNotFound,"Store not active: "+id);e=i->second;}return e->store->flush();}
 Result<void> flush_all(){std::vector<std::shared_ptr<Entry>>v;{std::lock_guard<std::mutex>l(mu);for(auto&x:stores)v.push_back(x.second);}for(auto&e:v){auto r=e->store->flush();if(!r)return r;}return Result<void>::success();}
 Result<void> close_store(const std::string&id){std::lock_guard<std::mutex>l(mu);auto i=stores.find(id);if(i==stores.end())return Result<void>::error(MemoriaStatus::ErrorNotFound,"Store not active: "+id);auto e=i->second;if(e->leases)return Result<void>::error(MemoriaStatus::ErrorBusy,"Store is leased");if(cfg.flush_on_evict&&e->mode==VectorStorageMode::Disk){auto r=e->store->flush();if(!r)return r;}erase(e);return Result<void>::success();}
 void shutdown(){std::lock_guard<std::mutex>l(mu);shutdown_flag=true;for(auto&x:stores){if(cfg.flush_on_evict&&x.second->mode==VectorStorageMode::Disk)(void)x.second->store->flush();x.second->store->close();}stores.clear();paths.clear();lru.clear();}
 bool active(const std::string&id)const{std::lock_guard<std::mutex>l(mu);return stores.count(id);}
 size_t count()const{std::lock_guard<std::mutex>l(mu);return stores.size();}
 size_t ram()const{std::lock_guard<std::mutex>l(mu);return total_ram();}
 std::vector<std::string> ids()const{std::lock_guard<std::mutex>l(mu);return {lru.begin(),lru.end()};}
private:
 mutable std::mutex mu;VectorManagerConfig cfg;bool shutdown_flag=false;std::unordered_map<std::string,std::shared_ptr<Entry>>stores;std::unordered_map<std::string,std::string>paths;std::list<std::string>lru;
 size_t total_ram()const{size_t n=0;for(auto&x:stores)n=detail::sat_add(n,x.second->store->stats().estimated_ram_bytes);return n;}
 void touch(const std::shared_ptr<Entry>&e){lru.splice(lru.begin(),lru,e->lru);}
 StoreLease make_lease(const std::shared_ptr<Entry>&e){auto p=std::make_unique<StoreLease::Impl>();p->entry=e;p->release=[this,w=std::weak_ptr<Entry>(e)]{if(auto x=w.lock()){std::lock_guard<std::mutex>g(mu);if(x->leases)--x->leases;}};return StoreLease(std::move(p));}
 void erase(const std::shared_ptr<Entry>&e){if(!e->path.empty())paths.erase(e->path);lru.erase(e->lru);stores.erase(e->id);e->store->close();}

};
VectorStoreManager::VectorStoreManager():impl_(std::make_unique<Impl>()){}VectorStoreManager::~VectorStoreManager()=default;
Result<void>VectorStoreManager::configure(const VectorManagerConfig&c){return impl_->configure(c);}Result<StoreLease>VectorStoreManager::acquire(const std::string&i){auto c=impl_->defaults();return impl_->acquire(i,c);}Result<StoreLease>VectorStoreManager::acquire(const std::string&i,const VectorStoreConfig&c){return impl_->acquire(i,c);}Result<std::vector<StoreLease>>VectorStoreManager::acquire_batch(const std::vector<StoreAcquireRequest>&r){return impl_->acquire_batch(r);}VectorStoreConfig VectorStoreManager::default_store_config()const{return impl_->defaults();}Result<void>VectorStoreManager::pin_store(const std::string&i){return impl_->pin(i,true);}Result<void>VectorStoreManager::unpin_store(const std::string&i){return impl_->pin(i,false);}bool VectorStoreManager::is_pinned(const std::string&i)const{return impl_->pinned(i);}Result<void>VectorStoreManager::flush(const std::string&i){return impl_->flush(i);}Result<void>VectorStoreManager::flush_all(){return impl_->flush_all();}Result<void>VectorStoreManager::close_store(const std::string&i){return impl_->close_store(i);}void VectorStoreManager::shutdown(){impl_->shutdown();}bool VectorStoreManager::is_active(const std::string&i)const{return impl_->active(i);}size_t VectorStoreManager::active_store_count()const{return impl_->count();}size_t VectorStoreManager::total_estimated_ram_bytes()const{return impl_->ram();}std::vector<std::string>VectorStoreManager::active_store_ids()const{return impl_->ids();}
} // namespace simulacrum::memoria
