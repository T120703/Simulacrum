#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
static void check(bool x,const char* why){if(!x)throw std::runtime_error(why);}
static void vnext_contract(){
 auto defs=parse_pipeline_definitions(R"({"schema_version":1,"profile":"assistant","cache":{"max_loaded_packs":2,"total_ram_budget_bytes":4096},"embedding":{"fingerprint_policy":"strict"},"preprocess":{"split":{"enabled":true,"connectors":["and"],"strip_leading":true,"min_clause_chars":2,"max_clauses":3}},"emit":{"max_per_run":8,"max_per_unit":4,"expand_aliases":true,"max_alias_depth":8,"write_diagnostics_to_state":true},"gates":[{"schema_version":1,"depth":0,"lane":"dialogue","mode":"lexical","packs":["p"]}],"packs":[{"schema_version":1,"pack_id":"p","storage":{"identifier":"p.json","residency":"on_demand","read_only":true},"aliases":{"person":{"type":"state","key":"who","default":"friend"}},"emit_rules":[{"name":"reply","kind":"reply","summary":"{person}: {intent.key} {intent.meta.label}"}]}],"records":[{"key":"hi","pack_id":"p","patterns":["hi"],"metadata":{"label":"greeting"}},{"key":"bye","pack_id":"p","patterns":["bye"]}]})");
 check(defs.config.gates[0].lane=="dialogue"&&defs.config.profile=="assistant","named lane and profile");
 auto retriever=std::make_shared<InMemoryIntentRetriever>(nullptr,defs.config);
 retriever->upsert_group(defs.packs.front(),defs.records);
 IntentPipeline pipe(std::move(defs),retriever);IntentQuery q;q.text="hi and bye";q.state.set("who","Jane");
 auto r=pipe.process(q);
 check(r.intent.units.size()==2&&r.emission.intentions.size()==2,"injected retriever and connector split");
 check(r.intent.matches[0].source==MatchSource::Lexical&&r.intent.matches[0].lane=="dialogue","match provenance");
 check(r.emission.intentions[0].summary=="Jane: hi greeting"&&r.emission.intentions[0].profile=="assistant","intent templates and profile");
 check(r.intent.state.get_int("emit.count")==2,"emission diagnostics");
 pipe.set_enabled(false);check(pipe.process(q).intent.status==IntentStatus::Disabled,"pipeline kill switch");
 pipe.set_enabled(true);check(pipe.process(q).has_intentions(),"pipeline reenabled");
 ProceduralStepStream stream;
 check(stream.push("1. Fir").empty(),"partial step buffered");
 auto steps=stream.push("st\n2. Second");check(steps.size()==1&&steps[0].text=="First"&&steps[0].step_order==0,"incremental step");
 auto tail=stream.flush();check(tail.size()==1&&tail[0].text=="Second"&&tail[0].step_order==1,"flush step");
 stream.reset();stream.push("1. New");check(stream.flush()[0].step_order==0,"reset step order");
}
static void pack_contract(){
 auto defs=parse_pipeline_definitions(R"({
 "schema_version":1,"profile":"test","enrich":{"emit_diagnostics":true},
 "preprocess":{"split":{"enabled":true}},
 "gates":[{"schema_version":1,"depth":0,"lane":"dialog","mode":"lexical","packs":["p"],"scoring":{"min_margin":0.5}}],
 "packs":[{"schema_version":1,"pack_id":"p","defaults":{"min_margin":0},
 "triggers":{"guards":{"b":{"conditions":[{"key":"access","op":"exists"}]}}},
 "emit_rules":[{"name":"parent","kind":"goal","when":{"conditions":[{"key":"a","source":"intent","op":"active"}]}},
 {"name":"child","kind":"action","depends_on_previous_clause":true,"when":{"conditions":[{"key":"b","source":"intent","op":"active"}]}}]}],
 "records":[{"key":"a","pack_id":"p","patterns":["alpha"]},{"key":"b","pack_id":"p","patterns":["beta"]}]})");
 IntentPipeline pipeline(defs);
 IntentQuery query;query.text="alpha beta";
 auto first=pipeline.process(query);
 check(pipeline.config().profile=="test"&&first.intent.has_active_intents()&&first.intent.active_count==1,"guard isolates b");
 query.state.set("access",true);
 auto both=pipeline.process(query);
 check(both.intent.active_count==2&&both.intent.units.front().unit.state.get_int("intent.match_count")==2,"margin override and diagnostics");
 auto guarded=defs;
 guarded.packs.front().intent_guards["b"].conditions={{"a",StateOp::Active,"",ConditionSource::Intent,0}};
 IntentPipeline gated(guarded);
 check(gated.process(query).intent.active_count==2,"guard sees same gate producer");
 query.text="beta";
 check(!gated.process(query).intent.has_active_intents(),"guard requires active producer");
 query.text="alpha;beta";
 auto chain=pipeline.process(query);
 check(chain.emission.intentions.size()==2&&chain.emission.intentions.back().depends_on==std::vector<std::string>{chain.emission.intentions.front().emitted_id},"previous clause dependency");
 defs.packs.front().emit_rules.back().depends_on_previous_clause=false;
 defs.packs.front().emit_rules.back().depends_on_rules={"parent"};
 auto linked=IntentPipeline(defs).process(query);
 check(linked.ok()&&linked.emission.intentions.size()==2&&linked.emission.intentions.back().depends_on.front()==linked.emission.intentions.front().emitted_id,"prior unit rule link");
 query.text="unknown;beta";
 auto missing=pipeline.process(query);
 check(missing.emission.empty()&&!missing.emission.errors.empty(),"unresolved clause reported");
}
int main(){try{pack_contract();vnext_contract();
 auto defs=parse_pipeline_definitions(R"({"schema_version":1,"preprocess":{"split":{"enabled":true,"delimiters":[";"],"max_units":2}},"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["p"]}],"packs":[{"schema_version":1,"pack_id":"p","emit_rules":[{"name":"reply","kind":"reply","summary":"{state.who|friend}","when":{"conditions":[{"source":"intent","key":"hi","op":"active"}]}}]}],"records":[{"key":"hi","pack_id":"p","patterns":["hi"]}]})");
 IntentPipeline pipe(std::move(defs));IntentQuery q;q.text="hi;unknown";q.state.set("who","Jane");auto out=pipe.process(q);check(out.ok()&&out.intent.units.size()==2&&out.emission.intentions.size()==1,"unit-first split and emit");check(out.emission.intentions[0].summary=="Jane","state template");IntentQuery overflow=q;overflow.text="hi;unknown;hi";auto merged=pipe.process(overflow);check(merged.intent.units.size()==2&&merged.intent.units[1].unit.text.find("hi")!=std::string::npos,"split budget retains tail");pipe.recognizer().set_enabled(false);auto disabled=pipe.process(q);check(disabled.intent.status==IntentStatus::Disabled&&disabled.emission.empty(),"kill switch prevents emission");
 std::cout<<"[PASS] pipeline\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}