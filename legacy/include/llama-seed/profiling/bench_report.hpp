// include/llama-seed/profiling/bench_report.hpp
#pragma once
#include <cstddef>
#include <string>

namespace llamaseed {

struct BenchReport {
    std::string model_path;
    double model_load_ms     = 0.0;
    double context_init_ms   = 0.0;
    double prefill_ms        = 0.0;
    double ttft_ms           = 0.0;
    double decode_tps        = 0.0;
    double gen_tps           = 0.0;
    size_t prompt_tokens     = 0;
    size_t gen_tokens        = 0;
    size_t peak_rss_kb       = 0;

    std::string to_json() const;
};

} // namespace llamaseed