#pragma once
#include <cstddef>
#include <string>

namespace simulacrum::ui {

struct InferenceStats {
    size_t prompt_tokens  = 0;
    double decode_time_ms = 0.0;
    double decode_tps     = 0.0;

    bool   cache_hit      = false;
    size_t reused_tokens  = 0;
    double reuse_time_ms  = 0.0;
    double reuse_tps      = 0.0;

    size_t gen_tokens     = 0;
    double gen_time_ms    = 0.0;
    double gen_tps        = 0.0;

    double total_time_ms  = 0.0;

    size_t context_size          = 2048;
    double context_usage_percent = 0.0;
};

class StatsFormatter {
public:
    static std::string format_footer(const InferenceStats& stats);
    static std::string format_compact(const InferenceStats& stats);
    static std::string format_status_line(const InferenceStats& stats);

private:
    static std::string format_speed(double tps, const std::string& label);
    static std::string format_reuse(const InferenceStats& stats);
};

} // namespace simulacrum::ui
