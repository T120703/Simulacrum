// include/llama-seed/modes/arg_parser.hpp
#pragma once

#include <string>
#include <vector>
#include "llama-seed/platform/performance_controller.hpp"
#include "llama-seed/profiling/bench_config.hpp"          // ← BARU

namespace llamaseed::modes {

enum class RunMode {
    Chat,
    OneShot,
    Bench,
    BenchFull
};

struct CliArgs {
    RunMode     mode            = RunMode::Chat;
    
    std::string model_path      = "model/josiefied-qwen3-0.6b-abliterated-v1.q8_0/"
                                  "josiefied-qwen3-0.6b-abliterated-v1.q8_0.gguf";
    std::string prompt;
    std::string config_path;
    
    int         ctx_override    = 0;
    int         threads_override = 0;
    
    bool        raw_mode        = false;
    bool        bench_quick     = false;
    bool        show_help       = false;
    
    llamaseed::PerformanceMode perf_mode = llamaseed::PerformanceMode::Hybrid;
    std::vector<int> cpu_affinity;
    
    // ✅ FIX: pakai top-level enum, bukan nested
    llamaseed::BenchMode bench_mode = llamaseed::BenchMode::Cold;
};

struct AutoConfig {
    int n_ctx;
    int n_threads;
};

inline AutoConfig get_auto_config(llamaseed::PerformanceMode mode) {
    switch (mode) {
        case llamaseed::PerformanceMode::Hybrid:
            return {512, 2};
        case llamaseed::PerformanceMode::Performance:
            return {512, 2};
        case llamaseed::PerformanceMode::BatterySaver:
            return {512, 4};
        case llamaseed::PerformanceMode::Balanced:
            return {1024, 4};
    }
    return {512, 4};
}

bool parse_args(int argc, char** argv, CliArgs& out);
void print_usage();

} // namespace llamaseed::modes