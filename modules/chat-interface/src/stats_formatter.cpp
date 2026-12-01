#include "chat-interface/stats_formatter.hpp"
#include "chat-interface/text_utils.hpp"
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::ui {

namespace {
std::string pad_box_line(const std::string& body, int inner_width) {
    const std::string trimmed = text::utf8_truncate_to_width(body, inner_width);
    const int w = text::utf8_display_width(trimmed);
    const int pad = inner_width > w ? (inner_width - w) : 0;
    return "│ " + trimmed + std::string(static_cast<size_t>(pad), ' ') + " │\n";
}
} // namespace

std::string StatsFormatter::format_speed(double tps, const std::string& label) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(1) << tps << " t/s";
    return label + ": " + oss.str();
}

std::string StatsFormatter::format_reuse(const InferenceStats& stats) {
    if (!stats.cache_hit) return "reuse: -";
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "reuse: " << stats.reused_tokens << " tok @ "
        << std::fixed << std::setprecision(1) << stats.reuse_tps << " t/s";
    return oss.str();
}

std::string StatsFormatter::format_footer(const InferenceStats& stats) {
    constexpr int kInner = 46;
    std::ostringstream oss;
    oss << "╭────────────────────────────────────────────────╮\n";

    oss << pad_box_line(
        format_speed(stats.decode_tps, "decode") + " (" + std::to_string(stats.prompt_tokens) + " tok)",
        kInner);
    oss << pad_box_line(
        format_speed(stats.gen_tps, "gen   ") + " (" + std::to_string(stats.gen_tokens) + " tok)",
        kInner);

    oss << "├────────────────────────────────────────────────┤\n";
    oss << pad_box_line(format_reuse(stats), kInner);

    std::ostringstream total_oss;
    total_oss.imbue(std::locale::classic());
    total_oss << "total: " << std::fixed << std::setprecision(2)
              << (stats.total_time_ms / 1000.0) << " detik";
    oss << pad_box_line(total_oss.str(), kInner);

    oss << "╰────────────────────────────────────────────────╯\n";
    return oss.str();
}

std::string StatsFormatter::format_compact(const InferenceStats& stats) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "[" << std::fixed << std::setprecision(1)
        << "decode:" << stats.decode_tps << " gen:" << stats.gen_tps
        << " t/s | " << (stats.total_time_ms / 1000.0) << "s]";
    return oss.str();
}

std::string StatsFormatter::format_status_line(const InferenceStats& stats) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "ctx: " << static_cast<int>(stats.context_usage_percent) << "% | "
        << "decode: " << std::fixed << std::setprecision(1) << stats.decode_tps << " t/s | "
        << "gen: " << std::fixed << std::setprecision(1) << stats.gen_tps << " t/s | "
        << "reuse: " << stats.reused_tokens << " tok";
    return oss.str();
}

} // namespace simulacrum::ui
