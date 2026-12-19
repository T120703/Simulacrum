#include "ephemeral_vec_backend.hpp"
#include "metadata_eval.hpp"
#include "vector_codec.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <string_view>

namespace simulacrum::memoria {
namespace {
using detail::sat_add;
using detail::sat_mul;
}

Result<void> EphemeralVecBackend::open(const VectorStoreConfig& cfg, VectorTable& table) {
    cfg_=cfg; vec_table_=&table;
    if (!cfg_.db_path.empty()) return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"db_path must be empty for EphemeralRam");
    if (cfg_.max_ram_bytes < 4096) return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"max_ram_bytes must be >= 4096 for EphemeralRam");
    arena_.configure(true,cfg_.lock_memory,cfg_.strict_mlock);
    if (!arena_.probe_lock_page()) return Result<void>::error(MemoriaStatus::ErrorMemoryLockFailed,"Failed to mlock EphemeralRam arena page");
    if (cfg_.lock_memory && !table.probe_lock() && cfg_.strict_mlock) return Result<void>::error(MemoriaStatus::ErrorMemoryLockFailed,"Failed to mlock vector table");
    if (cfg_.dimension>0) { auto r=table.recompute_capacity(0); if(!r)return r; }
    is_open_=true; return Result<void>::success();
}
void EphemeralVecBackend::close(){ is_open_=false; arena_.configure(true,cfg_.lock_memory,cfg_.strict_mlock); slots_.clear(); live_bytes_=0; }
void EphemeralVecBackend::on_dimension_locked(int32_t d){cfg_.dimension=d;}
size_t EphemeralVecBackend::payload_bytes(const std::optional<std::string>& text,const MetadataMap& m) noexcept { size_t n=text?text->size():0; for(const auto& kv:m)n=sat_add(n,sat_add(kv.first.size(),kv.second.size())); return n; }
size_t EphemeralVecBackend::record_bytes(const SlotRecord& r) noexcept { size_t n=r.has_text?r.text_len:0; for(const auto& m:r.meta)n=sat_add(n,sat_add(m.k_len,m.v_len)); return n; }
Result<void> EphemeralVecBackend::stage_payload(const std::optional<std::string>& text,const MetadataMap& meta,SlotRecord& out,size_t& added){
 added=payload_bytes(text,meta); const size_t old=arena_.size(), end=sat_add(old,added);
 if(end==std::numeric_limits<size_t>::max())return Result<void>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,"EphemeralRam arena size overflow");
 if(added&&!arena_.resize(end))return Result<void>::error(MemoriaStatus::ErrorMemoryLockFailed,"Failed to allocate/lock EphemeralRam arena");
 char* p=arena_.data(); size_t c=old; out.has_text=text.has_value(); out.text_off=c; out.text_len=text?text->size():0;
 if(text&&!text->empty()){std::memcpy(p+c,text->data(),text->size());c+=text->size();}
 out.meta.reserve(meta.size()); for(const auto& kv:meta){MetaSlice s; s.k_off=c;s.k_len=kv.first.size();if(s.k_len){std::memcpy(p+c,kv.first.data(),s.k_len);c+=s.k_len;}s.v_off=c;s.v_len=kv.second.size();if(s.v_len){std::memcpy(p+c,kv.second.data(),s.v_len);c+=s.v_len;}out.meta.push_back(s);} return Result<void>::success();
}
Result<void> EphemeralVecBackend::prepare_upsert(const std::string&,const UpsertRequest& req,uint32_t slot,bool insert,int64_t now){
 const size_t incoming=payload_bytes(req.text,req.metadata), old=( !insert && slot<slots_.size()?record_bytes(slots_[slot]):0);
 const size_t per=sat_add(detail::bytes_per_slot_vector(vec_table_->dimension(),cfg_.precision),detail::kPerEntryIndexOverhead);
 if(sat_add(sat_add(incoming,insert?0:old),per)>cfg_.max_ram_bytes)return Result<void>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,"Entry payload exceeds EphemeralRam budget");
 auto over=[&](){size_t arena_base=arena_.size()>8192&&arena_.size()>sat_mul(live_bytes_,2)?live_bytes_:arena_.size();return sat_add(sat_add(arena_base,incoming),sat_mul(vec_table_->entry_count(),per))>cfg_.max_ram_bytes;};
 if(over()&&cfg_.full_policy==FullPolicy::EvictOldest){while(over()){uint32_t victim=vec_table_->oldest_slot_except(slot);if(victim==VectorTable::kNullSlot)break;vec_table_->zero_slot(victim);zero_slot_data(victim);vec_table_->remove_slot(victim);auto compacted=compact_arena();if(!compacted)return compacted;}}
 if(over())return Result<void>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,"Entry payload exceeds EphemeralRam budget");
 if(arena_.size()>8192&&arena_.size()>sat_mul(live_bytes_,2)){auto r=compact_arena();if(!r)return r;}
 SlotRecord staged; size_t added=0; auto sr=stage_payload(req.text,req.metadata,staged,added);if(!sr)return sr;
 const size_t after=live_bytes_>=old?live_bytes_-old:0;
 if(!insert){zero_slot_data(slot); if(vec_table_->created_at_of_slot(slot)==0)vec_table_->set_created_at_of_slot(slot,now);}else vec_table_->set_created_at_of_slot(slot,now);
 vec_table_->set_updated_at_of_slot(slot,now); if(slots_.size()<=slot)slots_.resize(slot+1);slots_[slot]=std::move(staged);live_bytes_=sat_add(after,added);return Result<void>::success();
}
void EphemeralVecBackend::commit_upsert(uint32_t,bool){}
Result<void> EphemeralVecBackend::update_metadata(const std::string&, uint32_t slot,
                                                   const MetadataMap& meta, int64_t now) {
    if (!vec_table_ || !vec_table_->is_slot_active(slot))
        return Result<void>::error(MemoriaStatus::ErrorNotFound, "Vector slot not found");

    std::optional<std::string> text;
    if (slot < slots_.size() && slots_[slot].has_text) {
        const auto& current = slots_[slot];
        text = current.text_len ? std::string(arena_.data() + current.text_off, current.text_len)
                                : std::string();
    }
    const size_t incoming = payload_bytes(text, meta);
    const size_t old = slot < slots_.size() ? record_bytes(slots_[slot]) : 0;
    const size_t per_entry = sat_add(detail::bytes_per_slot_vector(vec_table_->dimension(), cfg_.precision),
                                     detail::kPerEntryIndexOverhead);
    if (sat_add(sat_add(incoming, old), per_entry) > cfg_.max_ram_bytes)
        return Result<void>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,
                                   "Metadata update exceeds EphemeralRam budget");

    auto over_budget = [&]() {
        const size_t arena_base = arena_.size() > 8192 && arena_.size() > sat_mul(live_bytes_, 2)
            ? live_bytes_ : arena_.size();
        return sat_add(sat_add(arena_base, incoming),
                       sat_mul(vec_table_->entry_count(), per_entry)) > cfg_.max_ram_bytes;
    };
    if (over_budget() && cfg_.full_policy == FullPolicy::EvictOldest) {
        while (over_budget()) {
            const uint32_t victim = vec_table_->oldest_slot_except(slot);
            if (victim == VectorTable::kNullSlot) break;
            vec_table_->zero_slot(victim);
            zero_slot_data(victim);
            vec_table_->remove_slot(victim);
            auto compacted = compact_arena();
            if (!compacted) return compacted;
        }
    }
    if (over_budget())
        return Result<void>::error(MemoriaStatus::ErrorMemoryBudgetExceeded,
                                   "Metadata update exceeds EphemeralRam budget");
    if (arena_.size() > 8192 && arena_.size() > sat_mul(live_bytes_, 2)) {
        auto compacted = compact_arena();
        if (!compacted) return compacted;
    }

    SlotRecord staged;
    size_t added = 0;
    auto staged_result = stage_payload(text, meta, staged, added);
    if (!staged_result) return staged_result;
    const size_t after = live_bytes_ >= old ? live_bytes_ - old : 0;
    zero_slot_data(slot);
    if (slots_.size() <= slot) slots_.resize(slot + 1);
    slots_[slot] = std::move(staged);
    live_bytes_ = sat_add(after, added);
    vec_table_->set_updated_at_of_slot(slot, now);
    return Result<void>::success();
}
void EphemeralVecBackend::zero_slot_data(uint32_t s) noexcept {if(s>=slots_.size())return;auto& r=slots_[s];char* p=arena_.data();auto wipe=[&](size_t o,size_t n){if(n&&p&&o<=arena_.size()&&n<=arena_.size()-o){mem::secure_zero(p+o,n);live_bytes_-=std::min(live_bytes_,n);}};if(r.has_text)wipe(r.text_off,r.text_len);for(const auto& m:r.meta){wipe(m.k_off,m.k_len);wipe(m.v_off,m.v_len);}r=SlotRecord{};}
void EphemeralVecBackend::on_remove(uint32_t s){if(!vec_table_)return;vec_table_->zero_slot(s);zero_slot_data(s);if(arena_.size()>8192&&arena_.size()>sat_mul(live_bytes_,2))(void)compact_arena();}
Result<void> EphemeralVecBackend::flush(){return Result<void>::success();}
size_t EphemeralVecBackend::extra_ram_bytes()const noexcept{return arena_.capacity_bytes();}
size_t EphemeralVecBackend::locked_ram_bytes()const noexcept{return arena_.locked_bytes();}
bool EphemeralVecBackend::is_mlock_degraded()const noexcept{return cfg_.lock_memory&&!arena_.is_locked();}
std::string EphemeralVecBackend::space_id()const noexcept{return cfg_.space_id;}
Result<void> EphemeralVecBackend::load_record_for_slot(uint32_t slot, bool include_text,
                                                        bool include_metadata, bool include_embedding,
                                                        VectorRecord& out) const {
    if (!vec_table_ || !vec_table_->is_slot_active(slot) || slot >= slots_.size())
        return Result<void>::error(MemoriaStatus::ErrorNotFound, "Vector slot not found");

    out.id = vec_table_->id_of_slot(slot);
    out.text.reset();
    out.metadata.clear();
    out.embedding.clear();
    const auto& record = slots_[slot];
    const char* data = arena_.data();
    if (include_text && record.has_text)
        out.text = record.text_len ? std::string(data + record.text_off, record.text_len) : std::string();
    if (include_metadata) {
        for (const auto& item : record.meta) {
            std::string key = item.k_len ? std::string(data + item.k_off, item.k_len) : std::string();
            std::string value = item.v_len ? std::string(data + item.v_off, item.v_len) : std::string();
            out.metadata.emplace(std::move(key), std::move(value));
        }
    }
    out.created_at = vec_table_->created_at_of_slot(slot);
    out.updated_at = vec_table_->updated_at_of_slot(slot);
    if (include_embedding) out.embedding = vec_table_->read_vector(slot);
    return Result<void>::success();
}
bool EphemeralVecBackend::matches(const SlotRecord& record, const MetadataFilter& filter) const noexcept {
    const char* data = arena_.data();
    for (const auto& condition : filter.conditions) {
        std::string_view current;
        bool found = false;
        for (const auto& item : record.meta) {
            const std::string_view key = item.k_len
                ? std::string_view(data + item.k_off, item.k_len) : std::string_view();
            if (key == condition.key) {
                current = item.v_len
                    ? std::string_view(data + item.v_off, item.v_len) : std::string_view();
                found = true;
                break;
            }
        }
        switch (condition.op) {
            case MetadataFilter::Condition::Op::Equals:
                if (condition.values.empty() || !found || current != condition.values.front()) return false;
                break;
            case MetadataFilter::Condition::Op::NotEquals:
                if (!condition.values.empty() && found && current == condition.values.front()) return false;
                break;
            case MetadataFilter::Condition::Op::In: {
                if (!found) return false;
                bool value_found = false;
                for (const auto& value : condition.values) {
                    if (current == value) { value_found = true; break; }
                }
                if (!value_found) return false;
                break;
            }
        }
    }
    return true;
}
Result<bool> EphemeralVecBackend::slot_matches_filter(uint32_t s,const MetadataFilter&f)const{if(!vec_table_||!vec_table_->is_slot_active(s)||s>=slots_.size())return Result<bool>::error(MemoriaStatus::ErrorNotFound,"Vector slot not found");return Result<bool>::success(matches(slots_[s],f));}
Result<void> EphemeralVecBackend::collect_matching_ids(const MetadataFilter&f,std::vector<std::string>&out)const{out.clear();if(!vec_table_)return Result<void>::success();for(uint32_t s=0;s<vec_table_->allocated_slots();++s)if(vec_table_->is_slot_active(s)&&s<slots_.size()&&matches(slots_[s],f))out.push_back(vec_table_->id_of_slot(s));std::sort(out.begin(),out.end());return Result<void>::success();}
Result<void> EphemeralVecBackend::compact_arena(){mem::LockedBuffer<char> next;next.configure(true,cfg_.lock_memory,cfg_.strict_mlock);if(live_bytes_){if(!next.resize(live_bytes_))return Result<void>::error(MemoriaStatus::ErrorMemoryLockFailed,"Failed to compact EphemeralRam arena");}else if(!next.probe_lock_page())return Result<void>::error(MemoriaStatus::ErrorMemoryLockFailed,"Failed to probe compacted EphemeralRam arena");char*d=next.data();const char*p=arena_.data();size_t c=0;for(uint32_t s=0;s<slots_.size();++s){if(!vec_table_->is_slot_active(s))continue;auto&r=slots_[s];if(r.has_text&&r.text_len){std::memcpy(d+c,p+r.text_off,r.text_len);r.text_off=c;c+=r.text_len;}else r.text_off=0;for(auto&m:r.meta){if(m.k_len){std::memcpy(d+c,p+m.k_off,m.k_len);m.k_off=c;c+=m.k_len;}else m.k_off=0;if(m.v_len){std::memcpy(d+c,p+m.v_off,m.v_len);m.v_off=c;c+=m.v_len;}else m.v_off=0;}}arena_=std::move(next);return Result<void>::success();}
Result<void> EphemeralVecBackend::clear(){arena_.configure(true,cfg_.lock_memory,cfg_.strict_mlock);slots_.clear();live_bytes_=0;(void)arena_.probe_lock_page();return Result<void>::success();}
} // namespace simulacrum::memoria
