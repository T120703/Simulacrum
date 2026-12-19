#pragma once

#include "machina/status.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::machina {

struct BatchTokenItem { int32_t token=0, pos=0, seq_id=0; bool want_logits=false; };
struct LlamaBatchConfig { uint32_t n_batch=512, n_seq_max=1, n_ctx=4096, n_ctx_seq=4096; bool kv_unified=true; };
struct ScheduledSlot {
    size_t slot_index=0; int32_t seq_id=-1; std::vector<int32_t> prompt_tokens;
    size_t prompt_offset=0; int32_t pos=0; size_t kv_tokens_used=0;
    int32_t max_tokens=0, generated_count=0, pending_token=-1;
    bool decoding=false, just_finished_prefill=false; int32_t batch_logit_idx=-1;
};
struct ReleasedSlot { size_t slot_index=0; int32_t seq_id=-1; FinishReason reason=FinishReason::Unknown; };

class LlamaBatchScheduler {
public:
    explicit LlamaBatchScheduler(LlamaBatchConfig cfg):cfg_(cfg) {
        cfg_.n_batch=std::max(1u,cfg_.n_batch); cfg_.n_seq_max=std::max(1u,cfg_.n_seq_max);
        cfg_.n_ctx=std::max(1u,cfg_.n_ctx); cfg_.n_ctx_seq=std::max(1u,cfg_.n_ctx_seq);
        per_seq_limit_=cfg_.kv_unified?std::min(cfg_.n_ctx,cfg_.n_ctx_seq):cfg_.n_ctx_seq;
        for(int32_t i=static_cast<int32_t>(cfg_.n_seq_max)-1;i>=0;--i) free_seq_ids_.push_back(i);
    }
    OperationStatus enqueue(size_t index,std::vector<int32_t> tokens,int32_t max_tokens,std::string& error) {
        if(tokens.empty()){error="Tokenization produced 0 tokens";return OperationStatus::ErrorInternal;}
        if(max_tokens<0){error="options.max_tokens must be >= 0";return OperationStatus::ErrorInvalidConfig;}
        if(tokens.size()>=per_seq_limit_){error="Prompt exceeds per-sequence context limit";return OperationStatus::ErrorTokenLimit;}
        ScheduledSlot slot;slot.slot_index=index;slot.prompt_tokens=std::move(tokens);slot.max_tokens=max_tokens;pending_.push_back(std::move(slot));return OperationStatus::Success;
    }
    void admit(bool cancel_pending,std::vector<size_t>& cancelled) {
        cancelled.clear();if(cancel_pending){while(!pending_.empty()){cancelled.push_back(pending_.front().slot_index);pending_.pop_front();}return;}
        while(!pending_.empty()&&!free_seq_ids_.empty()){
            const auto& front=pending_.front();const size_t need=front.prompt_tokens.size()+(front.max_tokens>0?1u:0u);
            if(cfg_.kv_unified&&!active_.empty()&&total_kv_used_+reserved_prefill_+need>cfg_.n_ctx)break;
            auto slot=std::move(pending_.front());pending_.pop_front();slot.seq_id=free_seq_ids_.back();free_seq_ids_.pop_back();
            reserved_prefill_+=slot.prompt_tokens.size();active_.push_back(std::move(slot));
        }
    }
    void build_step(std::vector<BatchTokenItem>& items,std::vector<ReleasedSlot>& limited) {
        items.clear();limited.clear();if(active_.empty())return;
        for(auto& s:active_){s.batch_logit_idx=-1;s.just_finished_prefill=false;}
        std::vector<bool> drop(active_.size(),false);const size_t n=active_.size(),start=decode_cursor_%n;bool dropped=false;
        for(size_t step=0;step<n;++step){const size_t i=(start+step)%n;auto& s=active_[i];if(!s.decoding)continue;
            if(static_cast<uint32_t>(s.pos)>=per_seq_limit_||(cfg_.kv_unified&&total_kv_used_+reserved_prefill_>=cfg_.n_ctx)){
                drop[i]=true;dropped=true;limited.push_back({s.slot_index,s.seq_id,FinishReason::ContextLimit});release_accounting(s);continue;
            }
            if(items.size()>=cfg_.n_batch) continue;
            s.batch_logit_idx=static_cast<int32_t>(items.size());items.push_back({s.pending_token,s.pos,s.seq_id,true});++s.pos;++s.kv_tokens_used;++total_kv_used_;
        }
        if(dropped) compact(drop);
        decode_cursor_=active_.empty()?0:(start+1)%active_.size();
        for(auto& s:active_){if(s.decoding||items.size()>=cfg_.n_batch)continue;const size_t rem=s.prompt_tokens.size()-s.prompt_offset;const size_t space=cfg_.n_batch-items.size();const size_t seq_room=per_seq_limit_>static_cast<uint32_t>(s.pos)?per_seq_limit_-static_cast<uint32_t>(s.pos):0;const size_t kv_room=cfg_.kv_unified?(cfg_.n_ctx>total_kv_used_?cfg_.n_ctx-total_kv_used_:0):seq_room;const size_t chunk=std::min({rem,space,seq_room,kv_room});if(!chunk)continue;
            for(size_t k=0;k<chunk;++k){const bool last=s.prompt_offset+k+1==s.prompt_tokens.size();if(last)s.batch_logit_idx=static_cast<int32_t>(items.size());items.push_back({s.prompt_tokens[s.prompt_offset+k],s.pos,s.seq_id,last});++s.pos;++s.kv_tokens_used;++total_kv_used_;if(reserved_prefill_)--reserved_prefill_;}
            s.prompt_offset+=chunk;if(s.prompt_offset==s.prompt_tokens.size()){s.decoding=true;s.just_finished_prefill=true;}
        }
    }
    void release_marked(const std::vector<bool>& mask,std::vector<int32_t>& freed){freed.clear();if(mask.size()!=active_.size())return;bool any=false;for(size_t i=0;i<active_.size();++i)if(mask[i]){any=true;freed.push_back(active_[i].seq_id);release_accounting(active_[i]);}if(any)compact(mask);}
    void abort_all_active(std::vector<int32_t>& freed){freed.clear();for(const auto& s:active_){freed.push_back(s.seq_id);release_accounting(s);}active_.clear();decode_cursor_=0;}
    bool has_work()const noexcept{return !pending_.empty()||!active_.empty();}
    std::vector<ScheduledSlot>& active_slots()noexcept{return active_;}
    const std::vector<ScheduledSlot>& active_slots()const noexcept{return active_;}
    size_t active_count()const noexcept{return active_.size();} size_t pending_count()const noexcept{return pending_.size();}
    size_t free_seq_count()const noexcept{return free_seq_ids_.size();} size_t total_kv_used()const noexcept{return total_kv_used_;}
    size_t reserved_prefill()const noexcept{return reserved_prefill_;} uint32_t per_seq_limit()const noexcept{return per_seq_limit_;}
    bool kv_unified()const noexcept{return cfg_.kv_unified;} uint32_t n_ctx()const noexcept{return cfg_.n_ctx;}
private:
    void release_accounting(const ScheduledSlot& s)noexcept{const size_t unfilled=s.prompt_tokens.size()-s.prompt_offset;reserved_prefill_-=std::min(reserved_prefill_,unfilled);total_kv_used_-=std::min(total_kv_used_,s.kv_tokens_used);if(s.seq_id>=0)free_seq_ids_.push_back(s.seq_id);}
    void compact(const std::vector<bool>& mask){std::vector<ScheduledSlot> keep;keep.reserve(active_.size());for(size_t i=0;i<active_.size();++i)if(!mask[i])keep.push_back(std::move(active_[i]));active_=std::move(keep);if(active_.empty())decode_cursor_=0;else decode_cursor_%=active_.size();}
    LlamaBatchConfig cfg_;uint32_t per_seq_limit_=1;std::deque<ScheduledSlot> pending_;std::vector<ScheduledSlot> active_;std::vector<int32_t> free_seq_ids_;size_t total_kv_used_=0,reserved_prefill_=0,decode_cursor_=0;
};
} // namespace simulacrum::machina
