#include "consilium/voluntas/session_visibility.hpp"
#include "consilium/voluntas/voluntas_engine.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
namespace simulacrum::consilium::voluntas {
namespace {
float finite(float x) { return std::isfinite(x) ? x : 0.0f; }
AgendaFilter all_items() { AgendaFilter f; f.open_only=false; return f; }
bool visible(const AgendaItem& a,const std::string& session){return session.empty()||detail::session_visible(a,session);}
bool ready(const AgendaItem&a,const std::unordered_map<IntentionId,IntentionStatus>& states){return std::all_of(a.depends_on.begin(),a.depends_on.end(),[&](auto d){auto it=states.find(d);return it!=states.end()&&it->second==IntentionStatus::Completed;});}
bool suppressed(const AgendaItem& item,const std::unordered_map<IntentionId,const AgendaItem*>& items,int64_t now) {
    std::unordered_set<IntentionId> seen{item.id};
    auto parent=item.parent_id;
    while(parent>0) {
        if(!seen.insert(parent).second) return true;
        auto it=items.find(parent);
        if(it==items.end()) return true;
        const auto& a=*it->second;
        if(a.paused || a.status==IntentionStatus::Blocked || is_closed_status(a.status) ||
           (a.status==IntentionStatus::Deferred && a.defer_until_ms>now)) return true;
        parent=a.parent_id;
    }
    return false;
}
std::unordered_map<IntentionId,const AgendaItem*> index_items(const std::vector<AgendaItem>& all) {
    std::unordered_map<IntentionId,const AgendaItem*> out;
    for(const auto& a:all) out[a.id]=&a;
    return out;
}
float score(const AgendaItem& a,const UrgencyProfile& p,int64_t now){
    double v=static_cast<double>(finite(a.urgency))*finite(p.weights.urgency_weight)+static_cast<double>(finite(a.importance))*finite(p.weights.importance_weight)+(a.kind==IntentionKind::Reply ? static_cast<double>(finite(a.social_expectation))*finite(p.weights.social_weight) : 0.0);
    auto kind=p.kind_bias.find(a.kind);if(kind!=p.kind_bias.end())v+=finite(kind->second);
    auto topic=p.topic_bias.find(a.topic_id);if(topic!=p.topic_bias.end())v+=finite(topic->second);
    if(a.horizon==GoalHorizon::Persistent)v+=finite(p.weights.persistent_horizon_bias);
    if(now>a.created_at_ms&&a.created_at_ms>0){double hours=static_cast<double>(now-a.created_at_ms)/3600000.0;v+=std::min(static_cast<double>(std::max(0.f,finite(p.weights.aging_cap))),hours*std::max(0.f,finite(p.weights.aging_rate_per_hour)));}
    if(p.noise.window_ms>0&&finite(p.noise.amplitude)>0){uint64_t x=static_cast<uint64_t>(a.id)^p.noise.seed^static_cast<uint64_t>(now/p.noise.window_ms);x^=x>>30;x*=0xbf58476d1ce4e5b9ULL;x^=x>>27;x*=0x94d049bb133111ebULL;x^=x>>31;v+=static_cast<double>(std::max(0.f,finite(p.noise.amplitude)))*(static_cast<double>(x%1000000)/500000.0-1.0);}
    return std::isfinite(v)?static_cast<float>(std::clamp(v,-static_cast<double>(std::numeric_limits<float>::max()),static_cast<double>(std::numeric_limits<float>::max()))):0.f;
}
}
VoluntasEngine::VoluntasEngine(std::shared_ptr<IAgendaStore> s):store_(std::move(s)){if(!store_)throw std::invalid_argument("VoluntasEngine requires store");}
namespace {
bool link_allowed(const AgendaItem& item,const AgendaItem& target) {
    return detail::session_visible(target,item.session_id);
}
bool valid_links(const IAgendaStore& store,const AgendaItem& item,
                 const std::unordered_map<IntentionId,const AgendaItem*>& batch={}) {
    auto allowed=[&](IntentionId id){
        auto found=batch.find(id);
        if(found!=batch.end())return link_allowed(item,*found->second);
        auto target=store.get_item(id);
        return target && link_allowed(item,*target);
    };
    return (!item.parent_id||allowed(item.parent_id)) &&
           std::all_of(item.depends_on.begin(),item.depends_on.end(),allowed);
}
}
IntentionId VoluntasEngine::add(AgendaItem a){
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if(!valid_links(*store_,a))return 0;
    return store_->create_item(std::move(a));
}
std::vector<IntentionId> VoluntasEngine::add_batch(std::vector<AgendaBatchEntry> batch){
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::unordered_map<std::string,const AgendaItem*> refs;
    std::unordered_map<IntentionId,const AgendaItem*> ids;
    for(const auto& entry:batch){
        refs.emplace(entry.ref,&entry.item);
        if(entry.item.id>0)ids.emplace(entry.item.id,&entry.item);
    }
    for(const auto& entry:batch){
        auto allowed=[&](const std::string& ref){
            auto it=refs.find(ref);
            return it!=refs.end()&&link_allowed(entry.item,*it->second);
        };
        if(!valid_links(*store_,entry.item,ids)||
           (!entry.parent_ref.empty()&&!allowed(entry.parent_ref))||
           !std::all_of(entry.depends_on_refs.begin(),entry.depends_on_refs.end(),allowed))return {};
    }
    std::vector<IntentionId> result;
    if(!store_->create_batch(batch,&result))return {};
    return result;
}
bool VoluntasEngine::update(const AgendaItem& a){
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto old=get(a.id);
    if(!old || old->session_id!=a.session_id || !valid_links(*store_,a))return false;
    if(old->parent_id!=a.parent_id||old->depends_on!=a.depends_on){
        std::vector<IntentionId> pending=a.depends_on;
        if(a.parent_id)pending.push_back(a.parent_id);
        std::unordered_set<IntentionId> visited;
        while(!pending.empty()){
            const auto id=pending.back();
            pending.pop_back();
            if(id==a.id)return false;
            if(!visited.insert(id).second)continue;
            auto node=get(id);
            if(!node)return false;
            if(node->parent_id)pending.push_back(node->parent_id);
            pending.insert(pending.end(),node->depends_on.begin(),node->depends_on.end());
        }
    }
    if(old->status!=a.status)return transition(a,a.status,a.updated_at_ms,a.session_id);
    return store_->update_item(a);
}
bool VoluntasEngine::set_status(IntentionId id,IntentionStatus s,int64_t now){
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    auto item=get(id);
    return item && transition(*item,s,now,item->session_id);
}
bool VoluntasEngine::transition(AgendaItem item,IntentionStatus s,int64_t now,const std::string& session){
    auto id=item.id;
    auto in_scope=[&](const AgendaItem& item){
        return detail::session_visible(item,session);
    };
    if(!in_scope(item))return false;
    item.status=s;
    if(now>0)item.updated_at_ms=now;
    if(!store_->update_item(item))return false;
    if(!is_closed_status(s))return true;
    auto all=list(all_items());
    std::unordered_set<IntentionId> parents{item.parent_id};
    if(s==IntentionStatus::Cancelled){
        std::unordered_set<IntentionId> cancelled{id};
        bool changed=true;
        while(changed){
            changed=false;
            for(auto& x:all){
                if(!in_scope(x)||!is_open_status(x.status))continue;
                if(!cancelled.count(x.parent_id)&&
                   std::none_of(x.depends_on.begin(),x.depends_on.end(),
                                [&](auto dep){return cancelled.count(dep);}))continue;
                x.status=IntentionStatus::Cancelled;
                if(now>0)x.updated_at_ms=now;
                if(!store_->update_item(x))return false;
                cancelled.insert(x.id);
                parents.insert(x.parent_id);
                changed=true;
            }
        }
    }
    // Wait until every cancellation is reflected in the child snapshot.
    for(auto parent:parents){
        if(!parent)continue;
        auto p=get(parent);
        if(!p||!in_scope(*p)||p->status!=IntentionStatus::WaitingChildren)continue;
        bool open=false,completed=false;
        for(const auto& child:all)if(child.parent_id==parent){
            open|=is_open_status(child.status);
            completed|=child.status==IntentionStatus::Completed;
        }
        if(open)continue;
        p->status=completed?IntentionStatus::Pending:IntentionStatus::Blocked;
        p->blocked_reason=completed?"":"children_cancelled";
        if(now>0)p->updated_at_ms=now;
        if(!store_->update_item(*p))return false;
    }
    return true;
}
std::optional<AgendaItem> VoluntasEngine::get(IntentionId id)const{std::lock_guard<std::recursive_mutex> l(mutex_);return store_->get_item(id);}
std::vector<AgendaItem> VoluntasEngine::list(const AgendaFilter& f)const{std::lock_guard<std::recursive_mutex> l(mutex_);return store_->list_items(f);}
void VoluntasEngine::set_base_urgency_profile(UrgencyProfile p){std::lock_guard<std::recursive_mutex> l(mutex_);base_=std::move(p);}
void VoluntasEngine::set_urgency_overlay(const std::string& n,UrgencyOverlay o){std::lock_guard<std::recursive_mutex> l(mutex_);if(!n.empty())overlays_[n]=std::move(o);}
bool VoluntasEngine::remove_urgency_overlay(const std::string& n){std::lock_guard<std::recursive_mutex> l(mutex_);return overlays_.erase(n)!=0;}
void VoluntasEngine::clear_urgency_overlays(){std::lock_guard<std::recursive_mutex> l(mutex_);overlays_.clear();}
UrgencyProfile VoluntasEngine::effective_urgency_profile()const{
    std::lock_guard<std::recursive_mutex> l(mutex_);auto p=base_;
    double urgency=finite(p.weights.urgency_weight),importance=finite(p.weights.importance_weight),social=finite(p.weights.social_weight),rate=finite(p.weights.aging_rate_per_hour),cap=finite(p.weights.aging_cap),persistent=finite(p.weights.persistent_horizon_bias),amplitude=finite(p.noise.amplitude);
    long double window=p.noise.window_ms;
    for(const auto& entry:overlays_){const auto&o=entry.second;double w=finite(o.weight);urgency+=w*finite(o.urgency_weight_delta);importance+=w*finite(o.importance_weight_delta);social+=w*finite(o.social_weight_delta);rate+=w*finite(o.aging_rate_per_hour_delta);cap+=w*finite(o.aging_cap_delta);persistent+=w*finite(o.persistent_horizon_bias_delta);amplitude+=w*finite(o.noise_amplitude_delta);p.noise.seed+=o.noise_seed_delta;window+=w*o.noise_window_ms_delta;for(const auto&v:o.kind_bias_delta)p.kind_bias[v.first]+=static_cast<float>(w*finite(v.second));for(const auto&v:o.topic_bias_delta)p.topic_bias[v.first]+=static_cast<float>(w*finite(v.second));}
    p.noise.window_ms=window>=std::numeric_limits<int64_t>::max()?std::numeric_limits<int64_t>::max():static_cast<int64_t>(std::max(0.L,window));
    auto safe=[](double v){return std::isfinite(v)?static_cast<float>(std::clamp(v,-static_cast<double>(std::numeric_limits<float>::max()),static_cast<double>(std::numeric_limits<float>::max()))):0.f;};
    p.weights.urgency_weight=safe(urgency);p.weights.importance_weight=safe(importance);p.weights.social_weight=safe(social);p.weights.aging_rate_per_hour=safe(rate);p.weights.aging_cap=std::max(0.f,safe(cap));p.weights.persistent_horizon_bias=safe(persistent);p.noise.amplitude=std::max(0.f,safe(amplitude));return p;
}
namespace {
struct Schedule {
    SelectResult selection;
    AgendaSnapshot snapshot;
};

Schedule evaluate_schedule(const std::vector<AgendaItem>& all, const UrgencyProfile& profile,
                           int64_t now, const std::string& session) {
    Schedule result;
    auto& r=result.selection;
    auto& snap=result.snapshot;
    const auto items=index_items(all);
    std::unordered_map<IntentionId,IntentionStatus> states;
    for(const auto& a:all)states[a.id]=a.status;
    float best=-std::numeric_limits<float>::infinity();
    for(const auto& a:all){
        if(!visible(a,session))continue;
        if(is_closed_status(a.status)){++snap.closed_items_count;continue;}
        ++snap.open_items_count;
        if(a.status==IntentionStatus::Blocked)++snap.blocked_items_count;
        const bool deferred=a.status==IntentionStatus::Deferred;
        if(deferred){
            ++snap.deferred_items_count;
            if(a.kind==IntentionKind::Reply)snap.reply_deferred=true;
        }
        if(!is_schedulable_status(a.status)||a.paused||!ready(a,states)||suppressed(a,items,now))continue;
        if(deferred && a.defer_until_ms>now){
            if(a.defer_until_ms>0 && (!r.earliest_wake_ms||a.defer_until_ms<r.earliest_wake_ms))
                r.earliest_wake_ms=a.defer_until_ms;
            continue;
        }
        if(!deferred)++snap.active_items_count;
        const bool forced=deferred && a.defer_until_ms>0;
        const auto value=score(a,profile,now);
        const bool earlier=a.sequence_order<r.item.sequence_order ||
            (a.sequence_order==r.item.sequence_order && a.id<r.item.id);
        if(!r.has_selection || (forced && !r.forced_by_timeout) ||
           (forced==r.forced_by_timeout && (value>best || (value==best && earlier)))){
            r.has_selection=true;
            r.item=a;
            r.forced_by_timeout=forced;
            best=value;
        }
    }
    snap.next_wake_ms=r.earliest_wake_ms;
    snap.forced_by_timeout=r.forced_by_timeout;
    if(r.has_selection){
        snap.has_active_item=true;
        snap.active_item_id=r.item.id;
        snap.active_item_kind=r.item.kind;
        snap.active_item_summary=r.item.summary;
    }
    return result;
}
}
SelectResult VoluntasEngine::select_next(int64_t now,const std::string& session){
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return evaluate_schedule(list(all_items()),effective_urgency_profile(),now,session).selection;
}
DirectiveResult VoluntasEngine::apply_directive(const DirectiveRequest& q){
    std::lock_guard<std::recursive_mutex> l(mutex_);DirectiveResult r;r.target_id=q.target_id;r.applied_directive=q.directive;if(q.directive==WorkDirective::None||q.session_id.empty())return r;
    if(q.target_id>0){auto target=get(q.target_id);if(!target||!visible(*target,q.session_id))return r;}
    for(auto a:list(all_items())){if(q.target_id>0&&a.id!=q.target_id&&a.parent_id!=q.target_id)continue;if(!visible(a,q.session_id)||!is_open_status(a.status))continue;
        if(q.directive==WorkDirective::Pause)a.paused=true;else if(q.directive==WorkDirective::Resume)a.paused=false;else if(q.directive==WorkDirective::Revise)a.summary=q.note;else if(q.directive==WorkDirective::Cancel){if(transition(a,IntentionStatus::Cancelled,q.now_ms,q.session_id)){r.accepted=true;++r.affected_count;}continue;}
        if(q.now_ms>0)a.updated_at_ms=q.now_ms;
        if(update(a)){r.accepted=true;++r.affected_count;}
    }
    return r;
}
size_t VoluntasEngine::wake_knowledge_gap(const std::string& topic,int64_t now){std::lock_guard<std::recursive_mutex> l(mutex_);size_t n=0;for(auto a:list(all_items()))if(a.status==IntentionStatus::Blocked&&a.blocked_reason=="knowledge_gap"&&(topic.empty()||a.topic_id==topic)){a.status=IntentionStatus::Pending;a.blocked_reason.clear();if(now>0)a.updated_at_ms=now;if(update(a))++n;}return n;}
AgendaSnapshot VoluntasEngine::snapshot(int64_t now,const std::string& session)const{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return evaluate_schedule(list(all_items()),effective_urgency_profile(),now,session).snapshot;
}
std::vector<WorkRevision> VoluntasEngine::list_revisions(IntentionId id)const{std::lock_guard<std::recursive_mutex> l(mutex_);return store_->list_revisions(id);}
PruneResult VoluntasEngine::prune_closed(const PruneOptions&o){std::lock_guard<std::recursive_mutex> l(mutex_);return store_->prune(o);}
void VoluntasEngine::clear(){std::lock_guard<std::recursive_mutex> l(mutex_);store_->clear();}
}
