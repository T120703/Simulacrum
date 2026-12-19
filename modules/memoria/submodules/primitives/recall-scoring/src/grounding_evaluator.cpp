#include "memoria/recall/grounding_evaluator.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_map>
namespace simulacrum::memoria {
GroundingReport GroundingEvaluator::evaluate(const GroundingInput&in,const RecallConfig&cfg,float*out_sep){
    GroundingReport r;const auto*hits=in.hits;const std::vector<RecallHit> empty;if(!hits)hits=&empty;
    if(hits->empty()){r.status=GroundingStatus::Empty;r.reason="no_evidence";if(out_sep)*out_sep=0.f;return r;}
    bool has_block=false,has_conflict=false,has_verified=false,has_hypothesis=false,all_hypothesis=true;float top=0.f;
    for(const auto&h:*hits){top=std::max(top,h.signals.semantic_cal>0?h.signals.semantic_cal:h.score);if(h.blocks_action||h.effect==PolicyEffect::Block){has_block=true;r.blocking_ids.push_back(h.record.system.memory_id);}if(!h.conflict_with_ids.empty()||h.record.system.has_conflict){has_conflict=true;r.conflict_ids.insert(r.conflict_ids.end(),h.conflict_with_ids.begin(),h.conflict_with_ids.end());if(h.record.system.has_conflict)r.conflict_ids.push_back(h.record.system.memory_id);}if(h.record.system.epistemic==EpistemicLevel::Hypothesis)has_hypothesis=true;else{all_hypothesis=false;if(h.record.system.epistemic==EpistemicLevel::UserFact||h.record.system.epistemic==EpistemicLevel::Observation)has_verified=true;}}
    std::sort(r.conflict_ids.begin(),r.conflict_ids.end());r.conflict_ids.erase(std::unique(r.conflict_ids.begin(),r.conflict_ids.end()),r.conflict_ids.end());
    const float sep=std::max(0.f,in.top_semantic_cal-(in.background_count?in.background_median:0.f));if(out_sep)*out_sep=sep;r.has_verified_evidence=has_verified;r.has_hypothesis_only=has_hypothesis&&!has_verified;
    if(has_block){r.status=GroundingStatus::BlockedByPolicy;r.reason="blocking_policy_match";return r;}if(has_conflict){r.status=GroundingStatus::ConflictDetected;r.reason="conflicting_evidence";return r;}if(all_hypothesis&&has_hypothesis){r.status=GroundingStatus::HypothesisOnly;r.reason="hypothesis_without_verified_evidence";return r;}
    bool identifier_failure = in.oov_identifiers && !in.oov_identifiers->empty();
    if (in.extracted_identifiers && !in.extracted_identifiers->empty()) {
        float coverage_sum = 0.f;
        for (const auto& h : *hits) coverage_sum += std::clamp(h.signals.identifier_coverage, 0.f, 1.f);
        const float coverage = hits->empty() ? 0.f : coverage_sum / static_cast<float>(hits->size());
        identifier_failure = coverage < cfg.min_identifier_coverage;
        if (in.oov_identifiers && !in.oov_identifiers->empty()) identifier_failure = true;
    }
    if(!has_verified||top<cfg.min_grounding_score||identifier_failure||(!in.lexical_only_mode&&in.background_count>0&&sep<cfg.min_peak_separation)){r.status=GroundingStatus::Insufficient;r.reason=identifier_failure?"identifier_coverage_or_oov":"evidence_below_grounding_threshold";return r;}
    r.status=GroundingStatus::Grounded;r.reason="verified_evidence_sufficient";return r;
}
bool GroundingEvaluator::is_ambiguous_zone(const std::vector<RecallHit>&hits,const GroundingReport&report,const RecallConfig&cfg)noexcept{
    if (report.status == GroundingStatus::BlockedByPolicy ||
        report.status == GroundingStatus::ConflictDetected || hits.empty()) return false;
    float top = 0.f, second = 0.f;
    for (const auto& h : hits) {
        const float score = h.signals.semantic_cal > 0 ? h.signals.semantic_cal : h.score;
        if (score > top) { second = top; top = score; }
        else if (score > second) second = score;
    }
    return top >= cfg.ambiguous_low && top <= cfg.ambiguous_high &&
           (top - second) < cfg.min_peak_separation;
}
} // namespace simulacrum::memoria
