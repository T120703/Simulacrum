#pragma once
#include "memoria/recall/recall_types.hpp"
namespace simulacrum::memoria {
class ActivationScorer {
public:
    static float calibrate_semantic(float raw, const RecallConfig& config, const ScoringContext& context) noexcept;
    ScoringOutput score_and_select(std::vector<RecallCandidateInput> candidates,
                                   const RecallConfig& config, const ScoringContext& context) const;
};
}
