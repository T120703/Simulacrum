#include "trace_viewer/time_utils.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <cstdlib>

namespace trace_viewer {

namespace {
std::optional<int64_t> parse_epoch(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end = nullptr;
    errno = 0;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE) return std::nullopt;
    return static_cast<int64_t>(value);
}
}

std::optional<int64_t> parse_time_point(const std::string& text) {
    if (const auto epoch = parse_epoch(text)) return epoch;

    std::tm tm{};
    tm.tm_isdst = -1;
    std::istringstream input(text);
    input.imbue(std::locale::classic());

    std::string format;
    if (text.find('T') != std::string::npos) {
        format = text.size() > 16 ? "%Y-%m-%dT%H:%M:%S" : "%Y-%m-%dT%H:%M";
    } else if (text.find(' ') != std::string::npos) {
        format = text.size() > 16 ? "%Y-%m-%d %H:%M:%S" : "%Y-%m-%d %H:%M";
    } else {
        format = "%Y-%m-%d";
    }
    input >> std::get_time(&tm, format.c_str());
    if (input.fail()) return std::nullopt;

    const time_t seconds = std::mktime(&tm);
    if (seconds == static_cast<time_t>(-1)) return std::nullopt;
    return static_cast<int64_t>(seconds) * 1000;
}

bool parse_time_point(const std::string& text, int64_t& out_ms) {
    const auto value = parse_time_point(text);
    if (!value) return false;
    out_ms = *value;
    return true;
}

std::string format_timestamp(int64_t epoch_ms) {
    const std::time_t seconds = static_cast<std::time_t>(epoch_ms / 1000);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &seconds);
#else
    gmtime_r(&seconds, &tm);
#endif
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S") << '.'
        << std::setfill('0') << std::setw(3) << (epoch_ms >= 0 ? epoch_ms % 1000 : (1000 + epoch_ms % 1000) % 1000);
    return out.str();
}

std::string format_epoch_ms(int64_t epoch_ms) { return format_timestamp(epoch_ms); }

} // namespace trace_viewer
