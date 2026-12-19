#include "consilium/intentio/emitter/intention_emitter.hpp"
#include <algorithm>
#include <set>
#include <tuple>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
std::atomic<unsigned long long> next_id{1};
ActivationMap activations(const std::vector<IntentMatch>& matches){ActivationMap result;for(const auto& m:matches)if(m.accepted){auto& a=result[m.key];if(!a.accepted||a.score<m.score)a={true,m.score,m.pack_id};}return result;}
}
IntentionEmitter::IntentionEmitter(std::vector<IntentPackConfig> packs,EmitConfig config):packs_(std::move(packs)),config_(config){
 for(auto& p:packs_){
   std::vector<EmitRule> sorted;std::set<std::string> names,done;
   for(const auto& r:p.emit_rules)if(!names.insert(r.name).second)throw std::invalid_argument("duplicate emit rule");
   while(sorted.size()<p.emit_rules.size()){
     bool advanced=false;
     for(const auto& r:p.emit_rules){
       if(done.count(r.name))continue;
       bool ready=r.parent_rule.empty()||done.count(r.parent_rule);
       for(const auto& d:r.depends_on_rules)ready=ready&&done.count(d);
       if(ready){sorted.push_back(r);done.insert(r.name);advanced=true;}
     }
     if(!advanced)throw std::invalid_argument("unknown or cyclic emit dependency");
   }
   p.emit_rules=std::move(sorted);
 }
}
namespace {
bool binds_intent(const EmitRule& rule,const std::string& intent,
                  const SystemState& state,const ActivationMap& act){
 // Positive intent selectors bind the output. Other conditions remain gate checks.
 bool targeted=false,selected=false;
 for(const auto& condition:rule.when.conditions){
   if(condition.source==ConditionSource::Intent && condition.op==StateOp::Active){
     targeted=true;
     if(condition.key==intent && evaluate_condition(condition,state,act))selected=true;
   }
 }
 return !targeted||selected;
}

EmittedIntention make_emission(const IntentionEmitter& emitter,const IntentResult& input,
                               const IntentPackConfig& pack,const EmitRule& rule,
                               const SystemState& state,const std::string& intent,
                               size_t unit_index,size_t sequence,float confidence){
 EmittedIntention item;
 item.emitted_id="emit-"+std::to_string(next_id.fetch_add(1,std::memory_order_relaxed));
 item.rule_name=rule.name;
 item.kind=rule.kind;

 item.intent_key=intent;

 item.unit_order=unit_index;
 item.sequence_order=sequence;
 item.urgency=rule.urgency;
 item.importance=rule.importance;
 item.social_expectation=rule.social_expectation;
 item.confidence=confidence;
 std::map<std::string,std::string> context{{"intent.key",intent}};
 for(const auto& m:input.matches)if(m.key==intent&&m.accepted&&(unit_index==m.unit_index||rule.scope==EmitScope::Turn)){
 for(const auto& [k,v]:m.metadata)context["intent.meta."+k]=v;
 break;
 }
 for(const auto& [key,v]:rule.metadata)item.metadata[key]=emitter.resolve_template(v,state,pack.aliases,context);
 context.insert(item.metadata.begin(),item.metadata.end());
 for(const auto& [key,v]:item.metadata)context["meta."+key]=v;
 item.profile=emitter.resolve_template(rule.profile,state,pack.aliases,context);
 item.summary=emitter.resolve_template(rule.summary,state,pack.aliases,context);
 item.topic_id=emitter.resolve_template(rule.topic_id,state,pack.aliases,context);
 item.target_ref=emitter.resolve_template(rule.target_ref,state,pack.aliases,context);
 item.target=emitter.resolve_template(rule.target,state,pack.aliases,context);
 item.directive=emitter.resolve_template(rule.directive,state,pack.aliases,context);
 for(const auto& [key,v]:rule.params)item.params[key]=emitter.resolve_template(v,state,pack.aliases,context);
 return item;
}

struct EmissionLinks {
 std::map<std::tuple<size_t,std::string,std::string,std::string>,std::string> produced;
 std::map<size_t,std::string> last_in_unit;

 bool connect(EmittedIntention& item,const EmitRule& rule,const std::string& pack){
 const auto unit_index=item.unit_order;
 const auto& intent=item.intent_key;
 auto lookup=[&](const std::string& name)->std::string{std::string candidate;
 size_t nearest=0;
 bool ambiguous=false;
 for(auto it=produced.rbegin();it!=produced.rend();++it){
   const auto& [unit,owner,source,key]=it->first;
   if(unit>unit_index||owner!=pack||source!=name)continue;
   if(!candidate.empty()&&unit<nearest)break;
   if(key==intent)return it->second;
   ambiguous=!candidate.empty();
   candidate=it->second;
   nearest=unit;
 }
 return ambiguous?std::string{}:candidate;};
 if(!rule.parent_rule.empty()){item.parent_emitted_id=lookup(rule.parent_rule);if(item.parent_emitted_id.empty())return false;}
 for(const auto& dep:rule.depends_on_rules){auto id=lookup(dep);if(id.empty())return false;if(std::find(item.depends_on.begin(),item.depends_on.end(),id)==item.depends_on.end())item.depends_on.push_back(id);}
 if(rule.depends_on_previous_clause&&unit_index>0){
 auto prev=last_in_unit.find(unit_index-1);
 if(prev==last_in_unit.end())return false;
 if(std::find(item.depends_on.begin(),item.depends_on.end(),prev->second)==item.depends_on.end())item.depends_on.push_back(prev->second);
 }
 last_in_unit[unit_index]=item.emitted_id;
 produced[{unit_index,pack,rule.name,intent}]=item.emitted_id;
 return true;
 }
};
}
EmissionBatch IntentionEmitter::emit(const IntentResult& input) const {
 EmissionBatch out;if(!enabled()||!config_.enabled||input.status!=IntentStatus::Success)return out;
 EmissionLinks links;std::map<size_t,size_t> per_unit;
 auto emit_rule=[&](const IntentPackConfig& pack,const EmitRule& rule,const SystemState& state,const ActivationMap& act,size_t unit_index){if(out.intentions.size()>=config_.max_emissions_per_turn||per_unit[unit_index]>=config_.max_emissions_per_unit)return;if(!evaluate_trigger(rule.when,state,act))return;
 for(const auto& [intent,activation]:act){
 if(!activation.accepted||activation.group!=pack.pack_id)continue;
 if(!binds_intent(rule,intent,state,act))continue;
 if(out.intentions.size()>=config_.max_emissions_per_turn||per_unit[unit_index]>=config_.max_emissions_per_unit)break;
 auto item=make_emission(*this,input,pack,rule,state,intent,unit_index,out.intentions.size(),activation.score);
 if(item.profile.empty())item.profile=default_profile_;
 if(!links.connect(item,rule,pack.pack_id)){
    out.errors.push_back("unresolved dependency for "+rule.name+" in unit "+std::to_string(unit_index));
    continue;
 }
 ++per_unit[unit_index];out.intentions.push_back(std::move(item));
 }
 };
 for(const auto& unit:input.units){auto act=activations(unit.matches);for(const auto& pack:packs_)for(const auto& rule:pack.emit_rules)if(rule.scope==EmitScope::PerUnit)emit_rule(pack,rule,unit.state,act,unit.unit.index);}
 auto turn=activations(input.matches);for(const auto& pack:packs_)for(const auto& rule:pack.emit_rules)if(rule.scope==EmitScope::Turn)emit_rule(pack,rule,input.state,turn,input.units.empty()?0:input.units.back().unit.index);
 return out;
}
}
