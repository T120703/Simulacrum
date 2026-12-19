#include "consilium/voluntas/agenda_json.hpp"
#include <nlohmann/json.hpp>
#include <cmath>
#include <set>
namespace simulacrum::consilium::voluntas {
namespace {
using J=nlohmann::json;
bool allowed(const J& j,std::initializer_list<const char*> names){if(!j.is_object())return false;for(auto it=j.begin();it!=j.end();++it){bool found=false;for(auto n:names)if(it.key()==n)found=true;if(!found)return false;}return true;}
void fail(std::string* e,const std::string& msg){if(e)*e=msg;}
bool read(const J& j,AgendaBatchEntry& e){
    if(!allowed(j,{"ref","parent_ref","depends_on_refs","id","parent_id","kind","status","horizon","session_id","topic_id","summary","blocked_reason","paused","sequence_order","depends_on","urgency","importance","social_expectation","defer_until_ms","batch_correlation_id","external_emitted_id","payload","created_at_ms","updated_at_ms"}))return false;
    auto& i=e.item;
    if(j.contains("ref")){if(!j.at("ref").is_string())return false;e.ref=j.at("ref").get<std::string>();}
    if(j.contains("parent_ref")){if(!j.at("parent_ref").is_string())return false;e.parent_ref=j.at("parent_ref").get<std::string>();}
    if(j.contains("depends_on_refs")){if(!j.at("depends_on_refs").is_array())return false;for(const auto&d:j.at("depends_on_refs")){if(!d.is_string())return false;e.depends_on_refs.push_back(d.get<std::string>());}}
    if(j.contains("kind")){if(!j.at("kind").is_string()||!parse_intention_kind(j.at("kind").get<std::string>(),i.kind))return false;}
    if(j.contains("status")){if(!j.at("status").is_string()||!parse_intention_status(j.at("status").get<std::string>(),i.status))return false;}
    if(j.contains("horizon")){if(!j.at("horizon").is_string()||!parse_goal_horizon(j.at("horizon").get<std::string>(),i.horizon))return false;}
#define STR(k,f) if(j.contains(k)){if(!j.at(k).is_string())return false;i.f=j.at(k).get<std::string>();}
#define INT(k,f) if(j.contains(k)){if(!j.at(k).is_number_integer())return false;i.f=j.at(k).get<decltype(i.f)>();}
    INT("id",id) INT("parent_id",parent_id) STR("session_id",session_id) STR("topic_id",topic_id) STR("summary",summary) STR("blocked_reason",blocked_reason) STR("batch_correlation_id",batch_correlation_id) STR("external_emitted_id",external_emitted_id) INT("defer_until_ms",defer_until_ms) INT("created_at_ms",created_at_ms) INT("updated_at_ms",updated_at_ms)
#undef STR
#undef INT
    if(j.contains("payload"))i.payload=j.at("payload").is_string()?j.at("payload").get<std::string>():j.at("payload").dump();
    if(j.contains("paused")){if(!j.at("paused").is_boolean())return false;i.paused=j.at("paused").get<bool>();}
    if(j.contains("sequence_order")){if(!j.at("sequence_order").is_number_integer())return false;auto n=j.at("sequence_order").get<int64_t>();if(n<0)return false;i.sequence_order=static_cast<size_t>(n);}
    for(auto pair:{std::pair<const char*,float*>("urgency",&i.urgency),{"importance",&i.importance},{"social_expectation",&i.social_expectation}})if(j.contains(pair.first)){if(!j.at(pair.first).is_number())return false;*pair.second=j.at(pair.first).get<float>();if(!std::isfinite(*pair.second))return false;}
    if(j.contains("depends_on")){if(!j.at("depends_on").is_array())return false;for(const auto&x:j.at("depends_on")){if(!x.is_number_integer())return false;i.depends_on.push_back(x.get<IntentionId>());}}
    return i.id>=0&&i.parent_id>=0;
}
J encode(const AgendaItem&i){return J{{"id",i.id},{"parent_id",i.parent_id},{"kind",intention_kind_name(i.kind)},{"status",intention_status_name(i.status)},{"horizon",goal_horizon_name(i.horizon)},{"session_id",i.session_id},{"topic_id",i.topic_id},{"summary",i.summary},{"blocked_reason",i.blocked_reason},{"paused",i.paused},{"sequence_order",i.sequence_order},{"depends_on",i.depends_on},{"urgency",i.urgency},{"importance",i.importance},{"social_expectation",i.social_expectation},{"defer_until_ms",i.defer_until_ms},{"batch_correlation_id",i.batch_correlation_id},{"external_emitted_id",i.external_emitted_id},{"payload",i.payload},{"created_at_ms",i.created_at_ms},{"updated_at_ms",i.updated_at_ms}};}
}
bool parse_agenda_batch_json(const std::string&s,std::vector<AgendaBatchEntry>&out,std::string*e){try{auto root=J::parse(s);if(!allowed(root,{"schema_version","items"})||!root.contains("schema_version")||!root.at("schema_version").is_number_integer()||root.at("schema_version")!=1||!root.contains("items")||!root.at("items").is_array()){fail(e,"expected schema_version 1 with items array");return false;}std::vector<AgendaBatchEntry> tmp;std::set<std::string> refs;for(const auto&j:root.at("items")){AgendaBatchEntry x;if(!read(j,x)){fail(e,"invalid item");return false;}if(!x.ref.empty()&&!refs.insert(x.ref).second){fail(e,"duplicate ref");return false;}tmp.push_back(std::move(x));}for(const auto&x:tmp){if(!x.parent_ref.empty()&&!refs.count(x.parent_ref)){fail(e,"unknown parent_ref");return false;}for(const auto&d:x.depends_on_refs)if(!refs.count(d)){fail(e,"unknown depends_on_ref");return false;}}out=std::move(tmp);if(e)e->clear();return true;}catch(const std::exception&x){fail(e,x.what());return false;}}
bool serialize_agenda_json(const std::vector<AgendaItem>&items,std::string&out,std::string*e){try{J arr=J::array();for(const auto&i:items){if(!std::isfinite(i.urgency)||!std::isfinite(i.importance)||!std::isfinite(i.social_expectation))return false;arr.push_back(encode(i));}out=J{{"schema_version",1},{"items",arr}}.dump();if(e)e->clear();return true;}catch(const std::exception&x){fail(e,x.what());return false;}}
}
