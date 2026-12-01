// include/llama-seed/bench_config.hpp
#pragma once

namespace llamaseed {

// =============================================================================
// BENCHMARK MODE
// =============================================================================
// Cold : flush semua cache sebelum tiap run (akurat untuk cold start analysis)
// Warm : biarkan cache hangat (realistic untuk repeated usage)
// =============================================================================
enum class BenchMode {
    Cold,   // Flush page cache + CPU cache sebelum benchmark
    Warm    // Biarkan cache apa adanya (default usage pattern)
};

inline const char* bench_mode_name(BenchMode m) {
    switch (m) {
        case BenchMode::Cold: return "cold";
        case BenchMode::Warm: return "warm";
    }
    return "unknown";
}

} // namespace llamaseed