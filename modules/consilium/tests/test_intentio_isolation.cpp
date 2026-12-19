#include "consilium/intentio.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
int main(){try{
 auto d=parse_pipeline_definitions(R"({"schema_version":1,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"trigger_only","packs":["maintenance"]}],"packs":[{"schema_version":1,"pack_id":"maintenance","triggers":{"derived":[{"key":"pressure","when":{"conditions":[{"source":"state","key":"usage","op":"gt","value":85}]}}]},"enrich":{"pressure":{"hint":"compact"}},"emit_rules":[{"name":"maintain","kind":"maintenance","summary":"Compact {state.hint|none}","when":{"conditions":[{"source":"intent","key":"pressure","op":"active"}]}}]}]})");
 IntentPipeline pipe(std::move(d));IntentQuery q;q.state.set("usage",95);auto result=pipe.process(q);if(!result.ok()||result.intent.active_count!=1||result.emission.intentions.size()!=1||result.emission.intentions[0].summary!="Compact compact")throw std::runtime_error("isolation behavior");std::cout<<"[PASS] isolation\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
