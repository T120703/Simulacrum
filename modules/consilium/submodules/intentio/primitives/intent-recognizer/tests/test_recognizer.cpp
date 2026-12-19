#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
static void check(bool x,const char* m){if(!x)throw std::runtime_error(m);}
int main(){try{
 auto d=std::make_shared<IntentDefinitionSet>(parse_definitions(R"({"schema_version":1,"max_depths":3,"max_lanes_per_depth":3,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["base"],"scoring":{"top_k":1,"threshold":0.4}},{"schema_version":1,"depth":0,"lane":1,"mode":"trigger_only","packs":["aux"],"when":{"conditions":[{"source":"state","key":"never","op":"exists"}]}},{"schema_version":1,"depth":1,"lane":0,"mode":"trigger_only","packs":["aux"],"when":{"conditions":[{"source":"group","key":"base","op":"active"}]}}],"packs":[{"schema_version":1,"pack_id":"base"},{"schema_version":1,"pack_id":"aux","triggers":{"derived":[{"key":"follow","when":{"conditions":[{"source":"intent","key":"hello","op":"active"}]}}]}}],"records":[{"key":"hello","pack_id":"base","patterns":["hello"]},{"key":"world","pack_id":"base","patterns":["world"]}]})"));
 auto retriever=std::make_shared<InMemoryIntentRetriever>();for(const auto& p:d->packs){std::vector<IntentRecord> rows;for(const auto& r:d->records)if(r.pack_id==p.pack_id)rows.push_back(r);retriever->upsert_group(p,rows);}const IntentRecognizer r(retriever,d);IntentQuery q;q.text="hello world";auto out=r.process(q);
 check(out.ok()&&out.active_count==3,"accepted top_k must retain both hits and derived");
 check(out.matches.size()==3&&out.matches.back().key=="follow","depth barrier dependency");
 check(out.state.get_int("intent.active_count")==3,"fresh active count");
 q.text="unrelated";auto empty=r.process(q);check(empty.active_count==0&&empty.state.get_int("intent.active_count",-1)==0,"zero is honest");
 const_cast<IntentRecognizer&>(r).set_enabled(false);check(r.process(q).status==IntentStatus::Disabled,"kill switch");
 std::cout<<"[PASS] recognizer\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
