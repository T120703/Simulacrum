// include/llama-seed/profiling/device_profile.hpp
#pragma once

#include <string>
#include <vector>
#include <cstddef>

namespace llamaseed {

// =============================================================================
// DEVICE CAPABILITY REPORT
// =============================================================================
// Hasil dari run_device_capability_test() - 7 task profiling
// =============================================================================
struct DeviceCapabilityReport {
    // Task 1: Environment
    size_t ram_total_kb       = 0;
    size_t ram_available_kb   = 0;
    int    cpu_cores          = 0;
    bool   thermal_zones_available = false;
    
    // Task 2: Cold Start (median dari N runs)
    double cold_start_prefill_ms = 0.0;
    double cold_start_ttft_ms    = 0.0;
    double cold_start_gen_tps    = 0.0;
    size_t cold_start_peak_rss_kb = 0;
    
    // Task 3: n_ctx Sweep
    struct CtxSweepResult {
        int    n_ctx;
        size_t peak_rss_kb;
        double gen_tps;
    };
    std::vector<CtxSweepResult> ctx_sweep;
    int recommended_n_ctx = 2048;
    
    // Task 4: Threads Sweep
    struct ThreadsSweepResult {
        int    n_threads;
        double gen_tps;
    };
    std::vector<ThreadsSweepResult> threads_sweep;
    int recommended_n_threads = 4;
    
    // Task 5: UX Metrics
    double ttft_short_ms = 0.0;
    double ttft_long_ms  = 0.0;
    
    // Task 6: Memory Leak
    bool   memory_leak_detected = false;
    size_t rss_start_kb = 0;
    size_t rss_end_kb   = 0;
    
    // Task 7: Thermal Proxy
    bool   thermal_throttling_detected = false;
    double gen_tps_degradation_percent = 0.0;
    
    // Metadata
    std::string timestamp;
    std::vector<std::string> warnings;
    
    // Serialization
    std::string to_json() const;
};

} // namespace llamaseed