#pragma once

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

namespace simulacrum::rag {

constexpr size_t kPerEntryIndexOverhead = 128;

inline size_t sat_add(size_t a, size_t b) noexcept {
    return (a > std::numeric_limits<size_t>::max() - b)
               ? std::numeric_limits<size_t>::max()
               : (a + b);
}

inline size_t sat_mul(size_t a, size_t b) noexcept {
    if (a == 0 || b == 0) return 0;
    return (a > std::numeric_limits<size_t>::max() / b)
               ? std::numeric_limits<size_t>::max()
               : (a * b);
}

inline bool parse_non_negative_int32(const std::string& s, int32_t& out) noexcept {
    if (s.empty()) return false;
    int32_t val = 0;
    const char* begin = s.data();
    const char* end   = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(begin, end, val);
    if (ec != std::errc{} || ptr != end || val < 0) return false;
    out = val;
    return true;
}

inline bool valid_vector(const std::vector<float>& v) noexcept {
    if (v.empty()) return false;
    for (float x : v) {
        if (!std::isfinite(x)) return false;
    }
    return true;
}

inline int64_t unix_now_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace simulacrum::rag
