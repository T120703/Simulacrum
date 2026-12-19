#include "memoria/recall/activation_scorer.hpp"
#include "memoria/recall/grounding_evaluator.hpp"
#include "memoria/recall/recall_compiler.hpp"
#include "memoria/recall/recall_frame_cache.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace simulacrum::memoria;
namespace {
void check(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); }
RecallHit hit(const char* id, float score, EpistemicLevel epistemic=EpistemicLevel::UserFact) {
    RecallHit h; h.record.system.memory_id=id; h.record.system.epistemic=epistemic;
    h.score=score; h.signals.semantic_cal=score; h.signals.identifier_coverage=1.f;
    h.rendered_line=id; h.estimated_tokens=3; return h;
}
void compiler_tests() {
    RecallConfig cfg; RecallRequest req; req.profile=RecallProfile::ActionPreflight;
    req.query_text="  Need   Help? "; req.trigger_keys={"x"};
    auto plan=RecallCompiler::compile(req,cfg);
    check(plan.mandatory_only&&!plan.run_hybrid_search&&plan.run_triggers,"action-preflight no-query plan failed");
    check(RecallCompiler::normalize_query(" A  B ")=="a b","query normalization failed");
    req.profile=RecallProfile::Conversational; req.search_task.reset();
    check(RecallCompiler::compile(req,cfg).embedding_task==EmbeddingTask::QuestionAnswering,"conversational profile task failed");
    req.profile=RecallProfile::FactVerification;
    check(RecallCompiler::compile(req,cfg).embedding_task==EmbeddingTask::FactChecking,"fact profile task failed");
    req.profile=RecallProfile::TaskPlanning; req.context_tags={"coding"};
    check(RecallCompiler::compile(req,cfg).embedding_task==EmbeddingTask::CodeRetrieval,"coding task mapping failed");
    req.profile=RecallProfile::DeepHistory; req.max_graph_hops=1;
    check(RecallCompiler::compile(req,cfg).max_graph_hops>=2,"deep history hop floor failed");
    req.profile=RecallProfile::Custom; req.search_task=EmbeddingTask::Classification;
    check(RecallCompiler::compile(req,cfg).embedding_task==EmbeddingTask::Classification,"explicit task override failed");
    auto json=cfg.to_json(); json["default_max_hits"]=12;
    check(RecallConfig::from_json(json).default_max_hits==12,"config JSON round trip failed");
    RecallRequest a,b; a.query_text=b.query_text="same query"; a.context_tags={"z","a"};b.context_tags={"a","z"};
    check(RecallCompiler::compile(a,cfg).request_signature==RecallCompiler::compile(b,cfg).request_signature,"signature not canonical over filter order");
    b.topic_id="different";
    check(RecallCompiler::compile(a,cfg).request_signature!=RecallCompiler::compile(b,cfg).request_signature,"signature omitted scope");
}
void scoring_tests() {
    RecallConfig cfg; ScoringContext cx; cx.max_hits=8; cx.token_budget=100;
    RecallCandidateInput c; c.record.system.memory_id="semantic"; c.semantic_raw=.9f; c.estimated_tokens=4;
    ActivationScorer scorer; auto out=scorer.score_and_select({c},cfg,cx);
    check(out.selected_hits.size()==1&&out.selected_hits[0].score>0,"semantic candidate scoring failed");
    ScoringContext adaptive_context;adaptive_context.background_count=4;adaptive_context.background_median=.45f;adaptive_context.background_stddev=.05f;
    const float calibrated=ActivationScorer::calibrate_semantic(.8f,cfg,adaptive_context);
    check(calibrated>.5f&&calibrated<.7f,"adaptive EmbeddingGemma baseline calibration failed");
    auto no_signal=c; no_signal.record.system.memory_id="zero"; no_signal.semantic_raw=0; no_signal.contextual=1;no_signal.graph=1;no_signal.recency=1;
    check(scorer.score_and_select({no_signal},cfg,cx).selected_hits.empty(),"auxiliary signals bypassed semantic gate");
    auto lexical=no_signal; lexical.lexical_norm=.8f;cx.lexical_only_mode=true;
    check(scorer.score_and_select({lexical},cfg,cx).selected_hits.size()==1,"lexical-only mode failed");cx.lexical_only_mode=false;
    auto mismatch=c;mismatch.record.system.memory_id="mismatch";mismatch.identifier_coverage=0;
    cx.query_has_identifiers=true;
    const auto penalized=scorer.score_and_select({mismatch},cfg,cx);
    auto matched=c;matched.record.system.memory_id="matched";matched.identifier_coverage=1;
    const auto rewarded=scorer.score_and_select({matched},cfg,cx);
    check(penalized.selected_hits[0].score<rewarded.selected_hits[0].score,"identifier mismatch penalty failed");cx.query_has_identifiers=false;
    auto weak=c;weak.record.system.memory_id="weak";weak.semantic_raw=.65f;
    auto strong=c;strong.record.system.memory_id="strong";strong.semantic_raw=.95f;
    auto pruned=scorer.score_and_select({strong,weak},cfg,cx);
    check(pruned.selected_hits.size()==1&&pruned.pruned_candidates.size()==1&&pruned.pruned_candidates[0].reason=="relative_dropoff","relative dropoff pruning failed");
    auto mandatory=c;mandatory.record.system.memory_id="required";mandatory.effect=PolicyEffect::Require;mandatory.semantic_raw=0;mandatory.estimated_tokens=50;
    auto optional=c;optional.record.system.memory_id="optional";optional.estimated_tokens=50;
    cx.token_budget=1;
    auto packed=scorer.score_and_select({optional,mandatory},cfg,cx);
    check(packed.selected_hits.size()==1&&packed.selected_hits[0].is_mandatory,"mandatory-first token packing failed");
    auto anchor=c;anchor.record.system.memory_id="anchor";anchor.semantic_raw=.95f;
    auto graph=c;graph.channel=RecallChannel::GraphAssociation;graph.record.system.memory_id="graph";graph.semantic_raw=.95f;graph.anchor_trace=AnchorTrace{"anchor",2,RelationType::RelatedTo,"anchor"};
    cx.token_budget=100;RecallConfig graph_cfg=cfg;graph_cfg.relative_dropoff_margin=.9f;auto graph_out=scorer.score_and_select({anchor,graph},graph_cfg,cx);
    check(graph_out.selected_hits.size()==2&&graph_out.selected_hits[1].score<graph_out.selected_hits[0].score,"graph hop decay/anchor ordering failed");
}
void grounding_tests() {
    RecallConfig cfg; GroundingInput in;
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::Empty,"empty grounding status failed");
    std::vector<RecallHit> hs{hit("h",.8f,EpistemicLevel::Hypothesis)};in.hits=&hs;in.top_semantic_cal=.8f;
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::HypothesisOnly,"hypothesis status failed");
    hs={hit("low",.1f)};in.hits=&hs;in.top_semantic_cal=.1f;
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::Insufficient,"insufficient status failed");
    hs={hit("verified",.9f)};in.hits=&hs;in.top_semantic_cal=.9f;in.background_count=1;in.background_median=.1f;
    std::vector<std::string> ids{"ID-1"};in.extracted_identifiers=&ids;
    std::vector<std::string> oov{"ID-1"};in.oov_identifiers=&oov;
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::Insufficient,"OOV abstention failed");
    in.oov_identifiers=nullptr;hs[0].signals.identifier_coverage=.2f;
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::Insufficient,"low identifier coverage was accepted");
    hs[0].signals.identifier_coverage=1.f;float separation=0;
    check(GroundingEvaluator::evaluate(in,cfg,&separation).status==GroundingStatus::Grounded&&separation>.7f,"grounded status/peak separation failed");
    hs[0].conflict_with_ids={"other"};
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::ConflictDetected,"conflict status failed");
    hs[0].conflict_with_ids.clear();hs[0].effect=PolicyEffect::Block;hs[0].blocks_action=true;
    check(GroundingEvaluator::evaluate(in,cfg).status==GroundingStatus::BlockedByPolicy,"blocked status failed");
    hs={hit("a",.50f),hit("b",.49f)};GroundingReport report;report.status=GroundingStatus::Insufficient;
    check(GroundingEvaluator::is_ambiguous_zone(hs,report,cfg),"ambiguous zone detection failed");
}
void cache_tests() {
    RecallFrameCache cache(2);RecallFrame a;a.scope_key="a";a.request_signature="sig";a.store_revision=1;a.version_stamps["m"]=3;a.topic_id="topic";
    RecallFrame b;b.scope_key="b";cache.put(a);cache.put(b);check(cache.get_if_fresh("a","sig",1).has_value(),"same-revision cache hit failed");
    check(cache.get_if_fresh("a","bad",1)==std::nullopt,"signature mismatch accepted");
    check(cache.get_if_fresh("a","sig",2)==std::nullopt,"revision mismatch without validation accepted");
    check(cache.get_if_fresh("a","sig",2,[](const std::string&){return std::optional<uint64_t>(3);}).has_value(),"version-stamp validation failed");
    RecallFrame c;c.scope_key="c";cache.put(c);check(!cache.get("b").has_value()&&cache.size()==2,"LRU eviction failed");
    cache.mark_memory_changed("m");check(!cache.get("a").has_value(),"memory invalidation failed");
    cache.put(a);cache.mark_topic_changed("topic");check(!cache.get("a").has_value(),"topic invalidation failed");
    cache.put(a);cache.mark_all_stale();check(!cache.get_if_fresh("a","sig",1).has_value(),"global invalidation failed");
    cache.release();check(cache.size()==0,"cache release failed");
}
}
int main(){try{compiler_tests();scoring_tests();grounding_tests();cache_tests();std::cout<<"[PASS] recall compilation, scoring, grounding, and frame cache\n";return 0;}catch(const std::exception&e){std::cerr<<"[FAIL] "<<e.what()<<'\n';return 1;}}
