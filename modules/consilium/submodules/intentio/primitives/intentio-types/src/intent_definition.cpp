#include "consilium/intentio/types/intent_definition.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
using json=nlohmann::json;
void fields(const json& j,std::initializer_list<const char*> allowed,const std::string& ctx){
 if(!j.is_object())throw std::runtime_error(ctx+" must be object");
 for(auto i=j.begin();i!=j.end();++i){bool ok=false;for(auto key:allowed)if(i.key()==key)ok=true;if(!ok)throw std::runtime_error(ctx+": unknown/legacy field "+i.key());}
}
void schema(const json& j,const std::string& ctx){if(!j.contains("schema_version")||!j["schema_version"].is_number_integer()||j["schema_version"]!=1)throw std::runtime_error(ctx+": schema_version must be 1");}
std::string required(const json& j,const char* key){if(!j.contains(key)||!j[key].is_string()||j[key].get<std::string>().empty())throw std::runtime_error(std::string("missing ")+key);return j[key].get<std::string>();}
float score(const json& j,const char* key,float fallback){if(!j.contains(key))return fallback;if(!j[key].is_number())throw std::runtime_error(std::string(key)+" must be numeric");auto v=j[key].get<float>();if(!std::isfinite(v)||v<0||v>1)throw std::runtime_error(std::string(key)+" must be finite in [0,1]");return v;}
size_t positive(const json& j,const char* key,size_t fallback){if(!j.contains(key))return fallback;if(!j[key].is_number_unsigned()&&!j[key].is_number_integer())throw std::runtime_error(key);auto n=j[key].get<long long>();if(n<1)throw std::runtime_error(key);return static_cast<size_t>(n);}
std::vector<std::string> strings(const json& j,const char* key){std::vector<std::string> r;if(!j.contains(key))return r;if(!j[key].is_array())throw std::runtime_error(key);for(const auto& x:j[key]){if(!x.is_string()||x.get<std::string>().empty())throw std::runtime_error(key);r.push_back(x.get<std::string>());}return r;}
std::map<std::string,std::string> string_map(const json& j){if(!j.is_object())throw std::runtime_error("map must be object");std::map<std::string,std::string> r;for(auto i=j.begin();i!=j.end();++i){if(!i.value().is_string())throw std::runtime_error("map value must be string");r[i.key()]=i.value().get<std::string>();}return r;}
std::map<std::string,std::string> aliases(const json& j){
 if(!j.is_object())throw std::runtime_error("aliases must be object");
 std::map<std::string,std::string> out;
 for(auto it=j.begin();it!=j.end();++it){
   const auto& v=it.value();
   if(v.is_string()){out[it.key()]=v.get<std::string>();continue;}
   fields(v,{"type","value","key","default"},"alias");
   auto type=required(v,"type");
   if(type=="static")out[it.key()]=v.value("value",std::string());
   else if(type=="state"){
     auto key=required(v,"key");auto fallback=v.value("default",std::string());
     out[it.key()]="{state."+key+(fallback.empty()?"":"|"+fallback)+"}";
   }else throw std::runtime_error("invalid alias type");
 }
 return out;
}
StateOp op(const std::string& s){static const std::map<std::string,StateOp> m={{"exists",StateOp::Exists},{"not_exists",StateOp::NotExists},{"eq",StateOp::Eq},{"ne",StateOp::Ne},{"gt",StateOp::Gt},{"ge",StateOp::Ge},{"lt",StateOp::Lt},{"le",StateOp::Le},{"contains",StateOp::Contains},{"active",StateOp::Active},{"not_active",StateOp::NotActive}};auto i=m.find(s);if(i==m.end())throw std::runtime_error("unknown condition op "+s);return i->second;}
std::string scalar(const json& v){if(v.is_string())return v.get<std::string>();if(v.is_number()||v.is_boolean())return v.dump();throw std::runtime_error("condition value must be scalar");}
StateTrigger trigger(const json& j){fields(j,{"conditions","match"},"trigger");StateTrigger t;auto match=j.value("match",std::string("all"));if(match!="all"&&match!="any")throw std::runtime_error("invalid match");t.match_any=match=="any";if(!j.contains("conditions")||!j["conditions"].is_array()||j["conditions"].empty())throw std::runtime_error("conditions must be nonempty");for(const auto& x:j["conditions"]){fields(x,{"source","key","op","value","min_score"},"condition");TriggerCondition c;c.key=required(x,"key");auto s=x.value("source",std::string("state"));if(s=="intent")c.source=ConditionSource::Intent;else if(s=="group")c.source=ConditionSource::Group;else if(s!="state")throw std::runtime_error("invalid condition source");c.op=op(required(x,"op"));if(x.contains("value"))c.value=scalar(x["value"]);c.min_score=score(x,"min_score",0);if(c.source!=ConditionSource::State && c.op!=StateOp::Active&&c.op!=StateOp::NotActive)throw std::runtime_error("intent/group must use active op");if(c.source==ConditionSource::State&&(c.op==StateOp::Active||c.op==StateOp::NotActive))throw std::runtime_error("state cannot use active op");if(c.source==ConditionSource::State&&c.op!=StateOp::Exists&&c.op!=StateOp::NotExists&&!x.contains("value"))throw std::runtime_error("state comparison requires value");t.conditions.push_back(c);}return t;}
ScoringConfig scoring(const json& j){fields(j,{"threshold","min_margin","top_k","use_reranker"},"scoring");ScoringConfig c;c.threshold=score(j,"threshold",c.threshold);c.min_margin=score(j,"min_margin",0);c.top_k=positive(j,"top_k",c.top_k);c.use_reranker=j.value("use_reranker",false);return c;}
GateConfig gate(const json& j){fields(j,{"schema_version","gate_id","depth","lane","mode","when","scoring","packs"},"gate");schema(j,"gate");GateConfig g;g.gate_id=j.value("gate_id",std::string());if(!j.contains("depth")||!j["depth"].is_number_integer()||!j.contains("lane")||(!j["lane"].is_string()&&!j["lane"].is_number_integer()))throw std::runtime_error("gate depth/lane required");if(j["depth"]<0||j["depth"]>std::numeric_limits<int>::max())throw std::runtime_error("depth out of range");g.depth=j["depth"].get<int>();g.lane=j["lane"].is_string()?j["lane"].get<std::string>():j["lane"].dump();if(g.depth<0||(j["lane"].is_number_integer()&&j["lane"].get<long long>()<0)||g.lane.empty())throw std::runtime_error("empty lane");auto mode=j.value("mode",std::string("hybrid"));const std::map<std::string,GateMode> modes={{"deterministic",GateMode::Deterministic},{"lexical",GateMode::Lexical},{"semantic",GateMode::Semantic},{"hybrid",GateMode::Hybrid},{"trigger_only",GateMode::TriggerOnly}};auto it=modes.find(mode);if(it==modes.end())throw std::runtime_error("invalid gate mode");g.mode=it->second;if(j.contains("when"))g.when=trigger(j["when"]);if(j.contains("scoring"))g.scoring=scoring(j["scoring"]);g.packs=strings(j,"packs");if(g.packs.empty())throw std::runtime_error("gate packs required");return g;}
EmitRule rule(const json& j){fields(j,{"name","kind","scope","when","summary","topic_id","target_ref","profile","urgency","importance","social_expectation","target","directive","params","metadata","parent_rule","depends_on_rules","depends_on_previous_clause"},"emit_rule");EmitRule r;r.name=required(j,"name");auto k=required(j,"kind");const std::map<std::string,EmittedKind> kinds={{"reply",EmittedKind::Reply},{"goal",EmittedKind::Goal},{"action",EmittedKind::Action},{"maintenance",EmittedKind::Maintenance},{"custom",EmittedKind::Custom},{"directive",EmittedKind::Directive}};auto it=kinds.find(k);if(it==kinds.end())throw std::runtime_error("invalid kind");r.kind=it->second;auto scope=j.value("scope",std::string("per_unit"));if(scope=="turn")r.scope=EmitScope::Turn;else if(scope!="per_unit")throw std::runtime_error("invalid scope");if(j.contains("when"))r.when=trigger(j["when"]);r.summary=j.value("summary",std::string());r.topic_id=j.value("topic_id",std::string());r.target_ref=j.value("target_ref",std::string());r.profile=j.value("profile",std::string());r.urgency=score(j,"urgency",r.urgency);r.importance=score(j,"importance",r.importance);r.social_expectation=score(j,"social_expectation",r.social_expectation);r.target=j.value("target",std::string());r.directive=j.value("directive",std::string());
 if(r.kind==EmittedKind::Directive && r.directive!="pause" && r.directive!="resume" &&
    r.directive!="revise" && r.directive!="cancel" && r.directive.find('{')==std::string::npos)
    throw std::runtime_error("invalid directive");
 r.parent_rule=j.value("parent_rule",std::string());r.depends_on_previous_clause=j.value("depends_on_previous_clause",false);r.depends_on_rules=strings(j,"depends_on_rules");if(j.contains("params"))r.params=string_map(j["params"]);if(j.contains("metadata"))r.metadata=string_map(j["metadata"]);return r;}
IntentPackConfig pack(const json& j){fields(j,{"schema_version","pack_id","group_id","storage","residency","defaults","cues","aliases","triggers","enrich","emit_rules"},"pack");schema(j,"pack");IntentPackConfig p;p.pack_id=required(j,"pack_id");p.group_id=j.value("group_id",p.pack_id);if(p.group_id!=p.pack_id)throw std::runtime_error("group_id must equal pack_id");if(j.contains("storage")){const auto& st=j["storage"];if(st.is_string()){p.storage=st.get<std::string>();p.file_backed=true;p.read_only=true;}else{p.intent_keys=strings(st,"intent_keys");p.file_backed=st.contains("path");fields(st,{"path","identifier","residency","ram_budget_bytes","read_only","intent_keys"},"storage");p.storage=st.value("path",st.value("identifier",std::string()));p.ram_budget_bytes=st.contains("ram_budget_bytes")?positive(st,"ram_budget_bytes",0):0;p.read_only=st.value("read_only",true);}}auto res=j.value("residency",j.contains("storage")&&j["storage"].is_object()?j["storage"].value("residency",std::string("on_demand")):std::string("on_demand"));if(res=="pinned_ram")p.residency=Residency::PinnedRam;else if(res=="cold")p.residency=Residency::Cold;else if(res!="on_demand")throw std::runtime_error("invalid residency");if(j.contains("defaults")){
 const auto& defaults=j.at("defaults");
 fields(defaults,{"threshold","min_margin"},"defaults");
 if(defaults.contains("threshold"))p.defaults.threshold=score(defaults,"threshold",0);
 if(defaults.contains("min_margin"))p.defaults.min_margin=score(defaults,"min_margin",0);
}if(j.contains("cues"))p.cues=string_map(j["cues"]);if(j.contains("aliases"))p.aliases=aliases(j["aliases"]);if(j.contains("triggers")){auto t=j["triggers"];fields(t,{"guards","derived"},"triggers");if(t.contains("guards")){
 const auto& guards=t.at("guards");
 if(!guards.is_object())throw std::runtime_error("guards must be an object");
 if(guards.contains("conditions"))p.guards=trigger(guards);
 else for(auto it=guards.begin();it!=guards.end();++it)p.intent_guards.emplace(it.key(),trigger(it.value()));
}if(t.contains("derived")){if(!t["derived"].is_array())throw std::runtime_error("derived array required");for(const auto& d:t["derived"]){fields(d,{"key","when","metadata"},"derived");DerivedIntent x;x.key=required(d,"key");x.when=trigger(d.at("when"));if(d.contains("metadata"))x.metadata=string_map(d["metadata"]);p.derived.push_back(std::move(x));}}}if(j.contains("enrich")){if(!j["enrich"].is_object())throw std::runtime_error("enrich object required");for(auto i=j["enrich"].begin();i!=j["enrich"].end();++i)p.enrich[i.key()]=string_map(i.value());}if(j.contains("emit_rules")){if(!j["emit_rules"].is_array())throw std::runtime_error("emit_rules array required");for(const auto& r:j["emit_rules"])p.emit_rules.push_back(rule(r));}return p;}
IntentRecord record(const json& j,const std::string& pack_id){fields(j,{"key","pack_id","patterns","examples","negative_examples","threshold","metadata"},"record");IntentRecord r;r.key=required(j,"key");r.pack_id=required(j,"pack_id");if(r.pack_id!=pack_id)throw std::runtime_error("record pack mismatch");r.patterns=strings(j,"patterns");r.examples=strings(j,"examples");r.negative_examples=strings(j,"negative_examples");if(r.patterns.empty()&&r.examples.empty())throw std::runtime_error("record requires patterns or examples");if(j.contains("threshold"))r.threshold=score(j,"threshold",0);if(j.contains("metadata"))r.metadata=string_map(j["metadata"]);return r;}
bool number(const std::string& s,double& x){try{size_t n=0;x=std::stod(s,&n);return n==s.size()&&std::isfinite(x);}catch(...){return false;}}
}
bool evaluate_condition(const TriggerCondition& c,const SystemState& s,const ActivationMap& a){if(c.source!=ConditionSource::State){bool active=false;if(c.source==ConditionSource::Intent){auto i=a.find(c.key);active=i!=a.end()&&i->second.accepted&&i->second.score>=c.min_score;}else for(const auto& x:a)if(x.second.group==c.key&&x.second.accepted&&x.second.score>=c.min_score)active=true;return c.op==StateOp::Active?active:!active;}bool has=s.has(c.key);if(c.op==StateOp::Exists)return has;if(c.op==StateOp::NotExists)return !has;if(!has)return false;auto v=s.get_string(c.key);double x=0,y=0;bool numeric=number(v,x)&&number(c.value,y);switch(c.op){case StateOp::Eq:return numeric?x==y:v==c.value;case StateOp::Ne:return numeric?x!=y:v!=c.value;case StateOp::Gt:return numeric&&x>y;case StateOp::Ge:return numeric&&x>=y;case StateOp::Lt:return numeric&&x<y;case StateOp::Le:return numeric&&x<=y;case StateOp::Contains:return v.find(c.value)!=std::string::npos;default:return false;}}
bool evaluate_trigger(const StateTrigger& t,const SystemState& s,const ActivationMap& a){if(t.empty())return true;for(const auto& c:t.conditions){bool yes=evaluate_condition(c,s,a);if(t.match_any&&yes)return true;if(!t.match_any&&!yes)return false;}return !t.match_any;}
IntentioConfig parse_intentio_config(const std::string& text){auto j=json::parse(text);fields(j,{"schema_version","profile","max_depths","max_lanes_per_depth","cache","embedding","preprocess","enrich","emit","gates"},"config");schema(j,"config");IntentioConfig c;c.profile=j.value("profile",std::string());if(j.value("max_depths",json(8))>std::numeric_limits<int>::max()||j.value("max_lanes_per_depth",json(8))>std::numeric_limits<int>::max())throw std::runtime_error("matrix dimension out of range");c.max_depths=static_cast<int>(positive(j,"max_depths",8));c.max_lanes_per_depth=static_cast<int>(positive(j,"max_lanes_per_depth",8));if(j.contains("cache")){auto x=j["cache"];fields(x,{"semantic_fallback","frame_cache_size","query_cache_size","max_open_packs","ram_budget_bytes","lexical_fallback","max_loaded_packs","total_ram_budget_bytes"},"cache");if(x.contains("semantic_fallback"))c.semantic_fallback=x.at("semantic_fallback").get<bool>();if(x.contains("frame_cache_size")&&x.at("frame_cache_size")!=0)c.frame_cache_size=positive(x,"frame_cache_size",0);c.query_cache_size=positive(x,"query_cache_size",128);c.max_open_packs=positive(x,"max_open_packs",16);c.ram_budget_bytes=positive(x,"ram_budget_bytes",c.ram_budget_bytes);c.max_open_packs=positive(x,"max_loaded_packs",c.max_open_packs);c.ram_budget_bytes=positive(x,"total_ram_budget_bytes",c.ram_budget_bytes);c.lexical_fallback=x.value("lexical_fallback",true);}if(j.contains("embedding")){auto x=j["embedding"];fields(x,{"centering","background_examples","example_prefix","query_prefix","mrl_dimension","fingerprint_policy"},"embedding");c.embedding.fingerprint_policy=x.value("fingerprint_policy",std::string("strict"));if(c.embedding.fingerprint_policy!="strict"&&c.embedding.fingerprint_policy!="refresh"&&c.embedding.fingerprint_policy!="ignore")throw std::runtime_error("invalid fingerprint_policy");c.embedding.centering=x.value("centering",false);c.embedding.background_examples=strings(x,"background_examples");c.embedding.example_prefix=x.value("example_prefix",std::string());c.embedding.query_prefix=x.value("query_prefix",std::string());if(x.contains("mrl_dimension")){if(!x["mrl_dimension"].is_number_integer()||x["mrl_dimension"].get<int>()<0)throw std::runtime_error("invalid mrl_dimension");c.embedding.mrl_dimension=x["mrl_dimension"].get<size_t>();}}if(j.contains("preprocess")){auto p=j["preprocess"];fields(p,{"split"},"preprocess");if(p.contains("split")){auto x=p["split"];fields(x,{"enabled","delimiters","max_units","connectors","strip_leading","min_clause_chars","max_clauses"},"split");c.split.enabled=x.value("enabled",false);if(x.contains("delimiters"))c.split.delimiters=strings(x,"delimiters");c.split.max_units=positive(x,"max_clauses",positive(x,"max_units",8));c.split.connectors=strings(x,"connectors");c.split.strip_leading=x.value("strip_leading",true);c.split.min_clause_chars=positive(x,"min_clause_chars",1);}}if(j.contains("enrich")){auto x=j["enrich"];fields(x,{"emit_diagnostics"},"enrich");c.emit_diagnostics=x.value("emit_diagnostics",false);}if(j.contains("emit")){auto x=j["emit"];fields(x,{"enabled","max_emissions_per_turn","max_emissions_per_unit","max_per_run","max_per_unit","expand_aliases","max_alias_depth","write_diagnostics_to_state"},"emit");c.emit.enabled=x.value("enabled",true);c.emit.max_emissions_per_turn=positive(x,"max_emissions_per_turn",16);c.emit.max_emissions_per_unit=positive(x,"max_per_unit",positive(x,"max_emissions_per_unit",4));c.emit.max_emissions_per_turn=positive(x,"max_per_run",c.emit.max_emissions_per_turn);c.emit.expand_aliases=x.value("expand_aliases",true);c.emit.max_alias_depth=positive(x,"max_alias_depth",16);c.emit.write_diagnostics_to_state=x.value("write_diagnostics_to_state",false);}if(j.contains("gates")){if(!j["gates"].is_array())throw std::runtime_error("gates array required");for(const auto& g:j["gates"])c.gates.push_back(gate(g));}std::set<std::pair<int,std::string>> cells;for(const auto& g:c.gates){if(g.depth<0||g.depth>=c.max_depths||!cells.emplace(g.depth,g.lane).second)throw std::runtime_error("invalid/duplicate gate cell");}std::map<int,size_t> counts;for(const auto& g:c.gates)if(++counts[g.depth]>static_cast<size_t>(c.max_lanes_per_depth))throw std::runtime_error("too many lanes");return c;}
GateConfig parse_gate_config(const std::string& text){return gate(json::parse(text));}
IntentPackConfig parse_pack_config(const std::string& text){return pack(json::parse(text));}
std::vector<IntentRecord> parse_pack_records(const std::string& text,const std::string& id){auto j=json::parse(text);if(j.is_object())j=json::array({j});if(!j.is_array())throw std::runtime_error("records must be object or array");std::vector<IntentRecord> r;std::set<std::string> keys;for(const auto& x:j){auto v=record(x,id);if(!keys.insert(v.key).second)throw std::runtime_error("duplicate record key");r.push_back(std::move(v));}return r;}
std::string serialize_pack_records(const std::vector<IntentRecord>& records,const std::string& id){json j=json::array();std::set<std::string> seen;for(const auto& r:records){if(r.pack_id!=id||r.key.empty()||!seen.insert(r.key).second)throw std::runtime_error("invalid record export");j.push_back({{"key",r.key},{"pack_id",r.pack_id},{"patterns",r.patterns},{"examples",r.examples},{"negative_examples",r.negative_examples},{"metadata",r.metadata}});if(r.threshold)j.back()["threshold"]=*r.threshold;}return j.dump();}
void validate_links(const IntentDefinitionSet& d){build_intent_catalog(d);}
void build_intent_catalog(const IntentDefinitionSet& d){std::set<std::string> packs,keys;std::map<std::string,int> depth,group_depth;
 std::set<std::pair<int,std::string>> cells;
 std::map<int,int> lane_counts;
 for(const auto& gate:d.config.gates){
   if(gate.depth<0||gate.depth>=d.config.max_depths||gate.lane.empty()||
      ++lane_counts[gate.depth]>d.config.max_lanes_per_depth)
       throw std::runtime_error("invalid gate coordinates");
   if(!cells.emplace(gate.depth,gate.lane).second)throw std::runtime_error("duplicate gate cell");
   for(const auto& id:gate.packs){
     auto entry=group_depth.emplace(id,gate.depth);
     entry.first->second=std::min(entry.first->second,gate.depth);
   }
 }
 for(const auto& p:d.packs){if(!packs.insert(p.pack_id).second)throw std::runtime_error("duplicate pack");for(const auto& x:p.derived)if(!keys.insert(x.key).second)throw std::runtime_error("duplicate derived intent");}for(const auto& r:d.records){if(!packs.count(r.pack_id)||!keys.insert(r.key).second)throw std::runtime_error("unknown pack or duplicate key");}for(const auto& g:d.config.gates){for(const auto& p:g.packs)if(!packs.count(p))throw std::runtime_error("unknown gate pack "+p);for(const auto& p:g.packs){for(const auto& r:d.records)if(r.pack_id==p)depth[r.key]=std::min(depth.count(r.key)?depth[r.key]:g.depth,g.depth);for(const auto& x:d.packs)if(x.pack_id==p)for(const auto& v:x.derived)depth[v.key]=std::min(depth.count(v.key)?depth[v.key]:g.depth,g.depth);}}auto check=[&](const StateTrigger& t,int current){for(const auto& c:t.conditions){if(c.source==ConditionSource::Intent){if(!keys.count(c.key)|| (current>=0&&(!depth.count(c.key)||depth.at(c.key)>=current)))throw std::runtime_error("unknown/forward intent "+c.key);}else if(c.source==ConditionSource::Group&&(!packs.count(c.key)||(current>=0&&(!group_depth.count(c.key)||group_depth.at(c.key)>=current))))throw std::runtime_error("unknown group "+c.key);}};for(const auto& g:d.config.gates)check(g.when,g.depth);for(const auto& p:d.packs){check(p.guards,-1);
 for(const auto& guard_entry:p.intent_guards){
   const auto& name=guard_entry.first;
   const auto& guard=guard_entry.second;
   const bool own=std::any_of(d.records.begin(),d.records.end(),[&](const auto& r){return r.pack_id==p.pack_id&&r.key==name;}) ||
     std::any_of(p.derived.begin(),p.derived.end(),[&](const auto& r){return r.key==name;});
   if(!own)throw std::runtime_error("unknown guarded intent "+name);
   check(guard,-1);
 }
 for(const auto& x:p.derived){check(x.when,-1);}
 std::set<std::string> names;std::map<std::string,std::vector<std::string>> dependencies;for(const auto& r:p.emit_rules){if(!names.insert(r.name).second)throw std::runtime_error("duplicate rule");check(r.when,-1);dependencies[r.name]=r.depends_on_rules;if(!r.parent_rule.empty())dependencies[r.name].push_back(r.parent_rule);}std::map<std::string,int> colors;std::function<void(const std::string&)> visit=[&](const std::string& n){if(!names.count(n))throw std::runtime_error("unknown rule "+n);if(colors[n]==1)throw std::runtime_error("rule cycle");if(colors[n]==2)return;colors[n]=1;for(const auto& dep:dependencies[n])visit(dep);colors[n]=2;};for(const auto& n:names)visit(n);}
 std::map<std::string,std::vector<std::string>> derived_deps;
 for(const auto& p:d.packs){
  for(const auto& [key,_]:p.enrich)if(!keys.count(key))throw std::runtime_error("unknown enrichment intent "+key);
  for(const auto& [key,guard]:p.intent_guards)
     for(const auto& c:guard.conditions)if(c.source==ConditionSource::Intent)derived_deps[key].push_back(c.key);
  for(const auto& item:p.derived)
    for(const auto& condition:item.when.conditions)
      if(condition.source==ConditionSource::Intent)derived_deps[item.key].push_back(condition.key);
 }
 // Group triggers depend only on producers mounted in the same gate.
 for(const auto& gate:d.config.gates){
    auto mounted=[&](const std::string& id){
        return std::find(gate.packs.begin(),gate.packs.end(),id)!=gate.packs.end();
    };
    auto link=[&](const std::string& key,const StateTrigger& trigger){
        for(const auto& c:trigger.conditions){
            if(c.source!=ConditionSource::Group||!mounted(c.key))continue;
            for(const auto& row:d.records)
                if(row.pack_id==c.key&&row.key!=key)derived_deps[key].push_back(row.key);
            for(const auto& pack:d.packs)if(pack.pack_id==c.key)
                for(const auto& row:pack.derived)if(row.key!=key)derived_deps[key].push_back(row.key);
        }
    };
    for(const auto& pack:d.packs)if(mounted(pack.pack_id)){
        for(const auto& [key,guard]:pack.intent_guards)link(key,guard);
        for(const auto& row:pack.derived)link(row.key,row.when);
    }
 }
 std::map<std::string,int> derived_colors;
 std::function<void(const std::string&)> visit_derived=[&](const std::string& key){if(derived_colors[key]==1)throw std::runtime_error("derived intent cycle");if(derived_colors[key]==2)return;derived_colors[key]=1;for(const auto& ref:derived_deps[key])visit_derived(ref);derived_colors[key]=2;};
 for(const auto& [key,_]:derived_deps)visit_derived(key);
}
IntentDefinitionSet parse_definitions(const std::string& text){auto j=json::parse(text);fields(j,{"schema_version","profile","max_depths","max_lanes_per_depth","cache","embedding","preprocess","enrich","emit","gates","packs","records"},"definitions");IntentDefinitionSet d;auto c=j;c.erase("packs");c.erase("records");d.config=parse_intentio_config(c.dump());if(j.contains("packs")){if(!j["packs"].is_array())throw std::runtime_error("packs array required");for(const auto& p:j["packs"]){
    d.packs.push_back(pack(p));
    const auto& config=d.packs.back();
    for(const auto& key:config.intent_keys){
        IntentRecord identity;
        identity.key=key;identity.pack_id=config.pack_id;
        d.records.push_back(std::move(identity));
    }
 }}if(j.contains("records")){if(!j["records"].is_array())throw std::runtime_error("records array required");for(const auto& r:j["records"])d.records.push_back(record(r,required(r,"pack_id")));}validate_links(d);return d;}
IntentDefinitionSet load_definitions_from_json(const std::string& path){
 namespace fs=std::filesystem;
 auto read=[](const fs::path& p){std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("cannot open "+p.string());return std::string(std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>());};
 const fs::path base=fs::absolute(path).parent_path();auto root=json::parse(read(path));
 fields(root,{"schema_version","profile","max_depths","max_lanes_per_depth","cache","embedding","preprocess","enrich","emit","gates","packs","records"},"definitions");schema(root,"definitions");
 IntentDefinitionSet d;
 std::set<std::string> loaded_paths;
 // Link against declared identities without opening any record files.
 auto add_pack=[&](const json& raw,const fs::path& dir){
  const auto p=pack(raw);if(p.file_backed){
   const auto storage=fs::absolute(dir/p.storage).lexically_normal();
   for(const auto& key:p.intent_keys){
      IntentRecord identity;
      identity.key=key;
      identity.pack_id=p.pack_id;
      d.records.push_back(std::move(identity));
   }
   auto resolved=p;resolved.storage=storage.string();d.packs.push_back(std::move(resolved));
  }else d.packs.push_back(p);
 };
 if(root.contains("packs")){
  if(!root["packs"].is_array())throw std::runtime_error("packs must be array");
  for(const auto& entry:root["packs"]){
   if(entry.is_string()){auto p=fs::absolute(base/entry.get<std::string>()).lexically_normal();if(!loaded_paths.insert(p.string()).second)throw std::runtime_error("duplicate pack path");add_pack(json::parse(read(p)),p.parent_path());}
   else add_pack(entry,base);
  }
 }
 json gates=json::array();
 if(root.contains("gates")){
  if(!root["gates"].is_array())throw std::runtime_error("gates must be array");
  for(const auto& entry:root["gates"]){
   fs::path gate_dir=base;
   json raw=entry;
   if(entry.is_string()){auto p=fs::absolute(base/entry.get<std::string>()).lexically_normal();gate_dir=p.parent_path();raw=json::parse(read(p));}
   auto g=gate(raw);json refs=json::array();
   for(const auto& ref:g.packs){
    if(ref.find('/')!=std::string::npos || (ref.size()>=5 && ref.substr(ref.size()-5)==".json")){
     auto p=fs::absolute(gate_dir/ref).lexically_normal();auto raw_pack=json::parse(read(p));auto parsed=pack(raw_pack);refs.push_back(parsed.pack_id);
     if(loaded_paths.insert(p.string()).second)add_pack(raw_pack,p.parent_path());
    }else refs.push_back(ref);
   }
   raw["packs"]=std::move(refs);gates.push_back(std::move(raw));
  }
 }
 root["gates"]=std::move(gates);
 auto embedded=root;embedded.erase("packs");embedded.erase("records");d.config=parse_intentio_config(embedded.dump());
 if(root.contains("records")){if(!root["records"].is_array())throw std::runtime_error("records must be array");for(const auto& x:root["records"])d.records.push_back(record(x,required(x,"pack_id")));}
 validate_links(d);return d;
}
}
