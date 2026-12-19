#pragma once
#include "memoria/recall/recall_types.hpp"
namespace simulacrum::memoria {
class GroundingEvaluator {
public:
    static GroundingReport evaluate(const GroundingInput& input, const RecallConfig& config,
                                    float* out_peak_separation = nullptr);
    static bool is_ambiguous_zone(const std::vector<RecallHit>& hits,
                                  const GroundingReport& report, const RecallConfig& config) noexcept;
};
}
