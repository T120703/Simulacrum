#include "memoria/recall/activation_scorer.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_map>
namespace simulacrum::memoria {
float ActivationScorer::calibrate_semantic(float raw,const RecallConfig&cfg,const ScoringContext&ctx) noexcept {
    if(!std::isfinite(raw)) return 0.f;
    raw=std::clamp(raw,-1.f,1.f);
    constexpr float embeddinggemma2_default_baseline=0.20f;
    float baseline=std::max(cfg.semantic_baseline_floor,embeddinggemma2_default_baseline);
    if(cfg.use_adaptive_baseline&&ctx.background_count>0&&std::isfinite(ctx.background_median))
        baseline=std::max(cfg.semantic_baseline_floor,ctx.background_median+std::max(0.f,ctx.background_stddev));
    baseline=std::clamp(baseline,-0.95f,0.95f);
    return std::clamp((raw-baseline)/(1.f-baseline),0.f,1.f);
}
ScoringOutput ActivationScorer::score_and_select(std::vector<RecallCandidateInput> inputs,const RecallConfig&cfg,const ScoringContext&ctx)const {
    ScoringOutput out; std::vector<RecallHit> hits; hits.reserve(inputs.size());
    for(const auto& c:inputs){
        RecallHit h;h.channel=c.channel;h.effect=c.effect;h.trigger_keys=c.trigger_keys;h.conflict_with_ids=c.conflict_with_ids;h.superseded_by_id=c.superseded_by_id;h.anchor_trace=c.anchor_trace;h.rendered_line=c.rendered_line;h.estimated_tokens=c.estimated_tokens;h.record=c.record;
        h.is_mandatory=c.effect==PolicyEffect::Block||c.effect==PolicyEffect::Require||c.channel==RecallChannel::PinnedAlways||c.channel==RecallChannel::ById;
        h.blocks_action=c.effect==PolicyEffect::Block;
        auto&s=h.signals;s.semantic_raw=c.semantic_raw;s.semantic_cal=c.seed_semantic_cal>0?std::clamp(c.seed_semantic_cal,0.f,1.f):calibrate_semantic(c.semantic_raw,cfg,ctx);s.lexical=std::clamp(c.lexical_norm,0.f,1.f);s.identifier_coverage=std::clamp(c.identifier_coverage,0.f,1.f);s.contextual=std::clamp(c.contextual,0.f,1.f);s.difficulty=std::clamp(c.difficulty!=0?c.difficulty:ctx.task_difficulty,0.f,1.f);s.graph=std::clamp(c.graph,0.f,1.f);s.recency=std::clamp(c.recency,0.f,1.f);s.has_rerank=c.has_rerank;s.rerank=std::clamp(c.rerank_score,0.f,1.f);
        const bool semantic_gate=ctx.lexical_only_mode||s.semantic_cal>=cfg.min_semantic_gate;
        float relevance=ctx.lexical_only_mode?s.lexical:(semantic_gate?(0.65f*s.semantic_cal+cfg.lexical_weight*s.lexical+cfg.identifier_bonus*s.identifier_coverage):0.f);
        if(ctx.query_has_identifiers&&s.identifier_coverage<=0.f)relevance*=std::clamp(1.f-cfg.identifier_mismatch_penalty,0.f,1.f);
        float auxiliary=0.f;
        if(semantic_gate||ctx.lexical_only_mode) auxiliary=cfg.contextual_weight*s.contextual+cfg.difficulty_weight*s.difficulty+cfg.graph_weight*s.graph+cfg.recency_weight*s.recency;
        h.score=std::clamp(relevance+auxiliary,0.f,1.f);
        if(c.has_rerank&&semantic_gate) h.score=std::clamp((1.f-cfg.rerank_blend_weight)*h.score+cfg.rerank_blend_weight*s.rerank,0.f,1.f);
        s.final_score=h.score;hits.push_back(std::move(h));
    }
    // Graph-derived candidates are subordinate to their anchor evidence.
    for(auto&h:hits) if(h.channel==RecallChannel::GraphAssociation&&h.anchor_trace){
        float anchor=0.f;for(const auto&other:hits)if(other.record.system.memory_id==h.anchor_trace->anchor_id)anchor=std::max(anchor,other.score);
        const float cap=anchor*std::pow(std::clamp(cfg.graph_hop_decay,0.f,1.f),static_cast<float>(h.anchor_trace->hop_depth));
        h.score=std::min(h.score,cap);h.signals.final_score=h.score;
    }
    float top=0.f;for(const auto&h:hits)if(!h.is_mandatory)top=std::max(top,h.score);
    out.top_semantic_raw=0.f;out.top_semantic_cal=0.f;
    for(const auto&h:hits){out.top_semantic_raw=std::max(out.top_semantic_raw,h.signals.semantic_raw);out.top_semantic_cal=std::max(out.top_semantic_cal,h.signals.semantic_cal);}
    std::stable_sort(hits.begin(),hits.end(),[](const auto&a,const auto&b){if(a.is_mandatory!=b.is_mandatory)return a.is_mandatory>b.is_mandatory;if(a.score!=b.score)return a.score>b.score;return a.record.system.memory_id<b.record.system.memory_id;});
    const size_t max_hits=ctx.max_hits?ctx.max_hits:cfg.default_max_hits;const size_t budget=ctx.token_budget?ctx.token_budget:cfg.default_token_budget;
    for(auto&h:hits){
        std::string reason;
        if(!h.is_mandatory&&h.score<=0.f)reason="below_semantic_gate";
        else if(!h.is_mandatory&&top>0.f&&h.score<top*(1.f-cfg.relative_dropoff_margin))reason="relative_dropoff";
        else if(!h.is_mandatory&&out.selected_hits.size()>=max_hits)reason="max_hits";
        else if(!h.is_mandatory&&budget&&out.total_tokens_used+h.estimated_tokens>budget)reason="token_budget";
        if(!reason.empty()){out.pruned_candidates.push_back({h.record.system.memory_id,h.score,h.signals.semantic_raw,h.signals.identifier_coverage,reason});continue;}
        out.total_tokens_used+=h.estimated_tokens;out.selected_hits.push_back(std::move(h));
    }
    return out;
}
} // namespace simulacrum::memoria
