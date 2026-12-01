// include/llama-seed/platform/performance_controller.hpp
#pragma once

#include "llama-seed/platform/cpu_topology.hpp"
#include "runtime/context.hpp"
#include "runtime/model.hpp"
#include <memory>
#include <vector>

namespace llamaseed {

// =============================================================================
// PERFORMANCE MODES
// =============================================================================
enum class PerformanceMode {
    Performance,    // Big cores only
    BatterySaver,   // Little cores only
    Balanced,       // All cores
    Hybrid          // Big→prefill, Little→gen
};

inline const char* performance_mode_name(PerformanceMode m) {
    switch (m) {
        case PerformanceMode::Performance:  return "performance";
        case PerformanceMode::BatterySaver: return "battery_saver";
        case PerformanceMode::Balanced:     return "balanced";
        case PerformanceMode::Hybrid:       return "hybrid";
    }
    return "unknown";
}

// =============================================================================
// PERFORMANCE CONTROLLER
// =============================================================================
class PerformanceController {
public:
    explicit PerformanceController(const CpuTopology& topology);
    
    void set_mode(PerformanceMode mode,
                  std::shared_ptr<agent::runtime::LlamaModel> model,
                  std::unique_ptr<agent::runtime::ExecutionContext>& ctx,
                  int& current_n_threads);
    
    void apply_affinity_for_phase(bool is_prefill);
    void set_manual_affinity(const std::vector<int>& cores);
    void reset_affinity();
    
    PerformanceMode current_mode() const { return current_mode_; }
    const CpuTopology& topology() const { return topology_; }
    
private:
    CpuTopology topology_;
    PerformanceMode current_mode_ = PerformanceMode::Hybrid;
    CpuTopology::AffinityConfig current_affinity_config_;
    std::vector<int> cpu_affinity_;
    
    void set_cpu_affinity_internal(const std::vector<int>& cores);
    void apply_auto_affinity();
};

} // namespace llamaseed