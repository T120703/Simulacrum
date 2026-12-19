#include "consilium/intentio/emitter/intention_emitter.hpp"
#include <iostream>
#include <stdexcept>
#include <set>
using namespace simulacrum::consilium::intentio;
static void check(bool yes,const char* why){if(!yes)throw std::runtime_error(why);}
int main(){try{
 IntentPackConfig pack;pack.pack_id="p";pack.aliases={{"salutation","Hi {state.name|friend}"},{"loop","{loop|fallback}"}};
 EmitRule first;first.name="one";first.kind=EmittedKind::Action;first.target="{salutation}";first.params["escaped"]="{{{state.name|friend}}}";first.profile="interactive";first.urgency=.8f;first.importance=.7f;first.social_expectation=.6f;first.summary="Summarize {state.name}";first.topic_id="topic-1";first.target_ref="{state.ref|fallback}";first.when.conditions={{"x",StateOp::Active,"",ConditionSource::Intent,0}};
 EmitRule second;second.name="two";second.kind=EmittedKind::Goal;second.parent_rule="one";second.depends_on_rules={"one"};second.scope=EmitScope::Turn;second.summary="{meta.title|untitled}";second.metadata={{"title","{loop}"}};second.when=first.when;pack.emit_rules={first,second};
 IntentResult ir;ir.state.set("name","Ava");UnitResult u;u.unit.index=7;u.state=ir.state;u.matches.push_back({"x","p",.93f,0,true,7,0,"0",{}});u.matches.push_back({"y","p",.95f,0,true,7,0,"0",{}});ir.units.push_back(u);ir.matches=u.matches;
 IntentionEmitter emitter({pack});auto batch=emitter.emit(ir);check(batch.intentions.size()==2,"two rule emissions");check(batch.intentions[0].kind==EmittedKind::Action&&batch.intentions[0].target=="Hi Ava","nested alias");check(batch.intentions[0].params.at("escaped")=="{Ava}","escaped braces");auto& emitted=batch.intentions[0];check(emitted.profile=="interactive"&&emitted.urgency==.8f&&emitted.importance==.7f&&emitted.social_expectation==.6f&&emitted.confidence==.93f,"public profile and scores");check(emitted.summary=="Summarize Ava"&&emitted.topic_id=="topic-1"&&emitted.target_ref=="fallback"&&emitted.unit_order==7,"public structured fields");check(batch.intentions[1].parent_emitted_id==batch.intentions[0].emitted_id&&batch.intentions[1].depends_on==std::vector<std::string>{batch.intentions[0].emitted_id},"causal DAG");check(batch.intentions[1].summary=="fallback","metadata cycle fallback");
 check(emitted.intent_key=="x"&&emitted.emitted_id=="emit-1","specific intent binding and first ID");
 EmitRule group;group.name="all";group.when.conditions={{"p",StateOp::Active,"",ConditionSource::Group,0}};
 pack.emit_rules={group};
 check(IntentionEmitter({pack}).emit(ir).intentions.size()==2,"group binds both intents");
 auto next=emitter.emit(ir);check(next.intentions[0].emitted_id!=batch.intentions[0].emitted_id,"monotonic cross-turn IDs");
 emitter.set_enabled(false);check(emitter.emit(ir).empty(),"disabled emitter");
 std::cout<<"[PASS] emitter\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
