#include "consilium/intentio/types/intent_definition.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
static void check(bool x,const char* m){if(!x)throw std::runtime_error(m);}
static bool rejects(const std::string& s){try{(void)parse_definitions(s);return false;}catch(const std::exception&){return true;}}
int main(){try{
 for(int v=2;v<=5;++v)check(rejects("{\"version\":"+std::to_string(v)+"}"),"legacy version accepted");
 auto d=parse_definitions(R"({"schema_version":1,"max_depths":3,"max_lanes_per_depth":2,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["base"]},{"schema_version":1,"depth":1,"lane":0,"mode":"trigger_only","when":{"conditions":[{"source":"group","key":"base","op":"active"}]},"packs":["base"]}],"packs":[{"schema_version":1,"pack_id":"base","group_id":"base","residency":"pinned_ram","emit_rules":[{"name":"reply","kind":"reply","summary":"Hello"}]}],"records":[{"key":"hello","pack_id":"base","patterns":["hello"],"examples":["hello there"]}]})");
 check(d.config.gates.size()==2&&d.packs[0].residency==Residency::PinnedRam,"schema parse");
 check(rejects(R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"p","emit_rules":[{"name":"r","kind":"reply","title":"legacy"}]}]})"),"legacy title accepted");
 check(rejects(R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"p"}],"gates":[{"schema_version":1,"depth":0,"lane":"x","packs":["p"],"when":{"conditions":[{"source":"group","key":"p","op":"active"}]}}]})"),"same-depth group accepted");
 auto rich=parse_pack_config(R"({"schema_version":1,"pack_id":"r","emit_rules":[{"name":"go","kind":"goal","profile":"planner","urgency":0.8,"importance":0.7,"social_expectation":0.6,"summary":"sum","topic_id":"topic","target_ref":"ref"}]})");
 check(rich.emit_rules[0].profile=="planner"&&rich.emit_rules[0].urgency==.8f&&rich.emit_rules[0].importance==.7f&&rich.emit_rules[0].social_expectation==.6f&&rich.emit_rules[0].summary=="sum"&&rich.emit_rules[0].topic_id=="topic"&&rich.emit_rules[0].target_ref=="ref","rule profile and fields parsed");
 check(rejects(R"({"schema_version":1,"phase_1_classify":{}})"),"legacy phase accepted");
 check(rejects(R"({"schema_version":1,"gates":[{"schema_version":1,"depth":1,"lane":0,"packs":["x"],"when":{"conditions":[{"source":"intent","key":"x","op":"active"}]}}],"packs":[{"schema_version":1,"pack_id":"x"}],"records":[{"key":"x","pack_id":"x","patterns":["x"]}]})"),"forward intent accepted");
 check(rejects(R"({"schema_version":1,"gates":[{"schema_version":1,"depth":0,"lane":0,"packs":["missing"]}]})"),"missing pack accepted");
 check(rejects(R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"x","emit_rules":[{"name":"a","kind":"reply","depends_on_rules":["b"]},{"name":"b","kind":"reply","parent_rule":"a"}]}]})"),"cycle accepted");
 check(rejects(R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"x","triggers":{"derived":[{"key":"a","when":{"conditions":[{"source":"intent","key":"b","op":"active"}]}},{"key":"b","when":{"conditions":[{"source":"intent","key":"a","op":"active"}]}}]}}]})"),"derived cycle accepted");
 check(rejects(R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"x","enrich":{"ghost":{"hint":"x"}}}]})"),"unknown enrichment accepted");
 auto rows=parse_pack_records(R"([{"key":"x","pack_id":"base","patterns":["hey"],"examples":["hello"],"negative_examples":["bye"],"threshold":0.7,"metadata":{"a":"b"}}])","base");check(parse_pack_records(serialize_pack_records(rows,"base"),"base")[0].negative_examples[0]=="bye","record roundtrip");
 SystemState s;s.set("x",5);ActivationMap a{{"hey",{true,0.8f,"base"}}};check(evaluate_condition({"base",StateOp::Active,"",ConditionSource::Group,0.5f},s,a),"group active");
 std::cout<<"[PASS] types\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
