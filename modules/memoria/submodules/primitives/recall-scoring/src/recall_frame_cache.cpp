#include "memoria/recall/recall_frame_cache.hpp"
namespace simulacrum::memoria {
RecallFrameCache::RecallFrameCache(size_t capacity):capacity_(capacity){}
void RecallFrameCache::touch_locked(std::unordered_map<std::string,Node>::iterator it){lru_.erase(it->second.lru);lru_.push_front(it->first);it->second.lru=lru_.begin();}
void RecallFrameCache::trim_locked(){while(frames_.size()>capacity_&&!lru_.empty()){const auto key=lru_.back();lru_.pop_back();frames_.erase(key);}}
void RecallFrameCache::set_capacity(size_t n){std::lock_guard<std::mutex>g(mutex_);capacity_=n;trim_locked();}
void RecallFrameCache::clear(){std::lock_guard<std::mutex>g(mutex_);frames_.clear();lru_.clear();}
void RecallFrameCache::put(RecallFrame f){if(f.scope_key.empty())return;std::lock_guard<std::mutex>g(mutex_);if(capacity_==0)return;const std::string key=f.scope_key;auto it=frames_.find(key);if(it!=frames_.end()){lru_.erase(it->second.lru);frames_.erase(it);}lru_.push_front(key);frames_.emplace(key,Node{std::move(f),lru_.begin()});trim_locked();}
std::optional<RecallFrame> RecallFrameCache::get(const std::string&key){std::lock_guard<std::mutex>g(mutex_);auto it=frames_.find(key);if(it==frames_.end()||it->second.frame.stale)return std::nullopt;touch_locked(it);return it->second.frame;}
std::optional<RecallFrame> RecallFrameCache::get_if_fresh(const std::string&key,const std::string&signature,uint64_t revision,const VersionLookupFn&lookup){std::lock_guard<std::mutex>g(mutex_);auto it=frames_.find(key);if(it==frames_.end()||it->second.frame.stale||it->second.frame.request_signature!=signature)return std::nullopt;auto&f=it->second.frame;if(f.store_revision!=revision){if(!lookup)return std::nullopt;for(const auto&stamp:f.version_stamps){const auto current=lookup(stamp.first);if(!current||*current!=stamp.second)return std::nullopt;}f.store_revision=revision;}touch_locked(it);return f;}
void RecallFrameCache::mark_memory_changed(const std::string&id){std::lock_guard<std::mutex>g(mutex_);for(auto&kv:frames_)if(kv.second.frame.version_stamps.count(id))kv.second.frame.stale=true;}
void RecallFrameCache::mark_topic_changed(const std::string&topic){std::lock_guard<std::mutex>g(mutex_);for(auto&kv:frames_)if(kv.second.frame.topic_id==topic)kv.second.frame.stale=true;}
void RecallFrameCache::mark_all_stale(){std::lock_guard<std::mutex>l(mutex_);for(auto&kv:frames_)kv.second.frame.stale=true;}
void RecallFrameCache::release_scope(const std::string&key){std::lock_guard<std::mutex>l(mutex_);auto i=frames_.find(key);if(i==frames_.end())return;lru_.erase(i->second.lru);frames_.erase(i);}
void RecallFrameCache::release(){std::lock_guard<std::mutex>l(mutex_);std::unordered_map<std::string,Node>().swap(frames_);std::list<std::string>().swap(lru_);}
size_t RecallFrameCache::size()const{std::lock_guard<std::mutex>g(mutex_);return frames_.size();}
} // namespace simulacrum::memoria
