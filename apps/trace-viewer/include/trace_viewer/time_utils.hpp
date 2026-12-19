#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace trace_viewer {

std::optional<int64_t> parse_time_point(const std::string& text);
bool parse_time_point(const std::string& text, int64_t& out_ms);
std::string format_timestamp(int64_t epoch_ms);
std::string format_epoch_ms(int64_t epoch_ms);

} // namespace trace_viewer
