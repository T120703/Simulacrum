#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
static void check(bool x,const char* msg){if(!x)throw std::runtime_error(msg);}
static void derived_chain(){
 auto defs=std::make_shared<IntentDefinitionSet>(parse_definitions(R"({"schema_version":1,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["p"]}],"packs":[{"schema_version":1,"pack_id":"p","triggers":{"derived":[{"key":"last","when":{"conditions":[{"source":"intent","key":"middle","op":"active"}]}},{"key":"middle","when":{"conditions":[{"source":"intent","key":"first","op":"active"}]}},{"key":"first","when":{"conditions":[{"source":"intent","key":"base","op":"active"}]}}]}}],"records":[{"key":"base","pack_id":"p","patterns":["hello"]}]})"));
 auto mem=std::make_shared<InMemoryIntentRetriever>();mem->upsert_group(defs->packs[0],defs->records);
 IntentRecognizer recognizer(mem,defs);IntentQuery q;q.text="hello";
 auto result=recognizer.process(q);check(result.active_count==4,"derived chain resolves in dependency order");
 q.text="empty";check(recognizer.process(q).active_count==0,"derived chain requires base");
}
int main(){try{derived_chain();
 auto defs=std::make_shared<IntentDefinitionSet>(parse_definitions(R"({"schema_version":1,"max_depths":2,"max_lanes_per_depth":2,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["a"]},{"schema_version":1,"depth":0,"lane":1,"mode":"trigger_only","packs":["b"]},{"schema_version":1,"depth":1,"lane":0,"mode":"trigger_only","packs":["b"],"when":{"conditions":[{"source":"group","key":"a","op":"active"}]}}],"packs":[{"schema_version":1,"pack_id":"a"},{"schema_version":1,"pack_id":"b","triggers":{"derived":[{"key":"follow","when":{"conditions":[{"source":"intent","key":"hello","op":"active"}]}}]}}],"records":[{"key":"hello","pack_id":"a","patterns":["hello"]}]})"));
 auto mem=std::make_shared<InMemoryIntentRetriever>();for(const auto& p:defs->packs){std::vector<IntentRecord> rs;for(const auto& r:defs->records)if(r.pack_id==p.pack_id)rs.push_back(r);mem->upsert_group(p,rs);}IntentRecognizer recog(mem,defs);IntentQuery q;q.text="hello";auto result=recog.process(q);check(result.active_count==2,"deep gate fires after barrier");int follow=0;for(const auto& m:result.matches)if(m.key=="follow"){++follow;check(m.depth==1,"same-depth lane may not read lane zero");}check(follow==1,"follow should fire exactly once");q.text="empty";q.state.set("intent.active_count",99);auto none=recog.process(q);check(none.active_count==0&&none.state.get_int("intent.active_count")==0,"stale input diagnostic removed");std::cout<<"[PASS] depth barriers\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
