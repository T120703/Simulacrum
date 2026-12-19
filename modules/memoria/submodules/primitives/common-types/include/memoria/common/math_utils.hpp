#pragma once

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <system_error>
#include <vector>

namespace simulacrum::memoria {

constexpr size_t kPerEntryIndexOverhead = 128;
inline size_t sat_add(size_t a, size_t b) noexcept {
    return a > std::numeric_limits<size_t>::max() - b ? std::numeric_limits<size_t>::max() : a + b;
}
inline size_t sat_mul(size_t a, size_t b) noexcept {
    if (a == 0 || b == 0) return 0;
    return a > std::numeric_limits<size_t>::max() / b ? std::numeric_limits<size_t>::max() : a * b;
}
inline bool parse_non_negative_int32(const std::string& s, int32_t& out) noexcept {
    if (s.empty()) return false;
    int32_t value = 0;
    const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size() || value < 0) return false;
    out = value;
    return true;
}
inline bool valid_vector(const std::vector<float>& v) noexcept {
    if (v.empty()) return false;
    for (float x : v) if (!std::isfinite(x)) return false;
    return true;
}
inline bool l2_normalize(std::vector<float>& v) noexcept {
    if (!valid_vector(v)) return false;
    double sq = 0.0;
    for (float x : v) sq += static_cast<double>(x) * x;
    if (sq <= 1e-24) return false;
    const float inv = static_cast<float>(1.0 / std::sqrt(sq));
    for (float& x : v) x *= inv;
    return true;
}
inline std::vector<float> mrl_truncate_and_normalize(const std::vector<float>& v, int32_t target_dim) {
    if (!valid_vector(v)) return {};
    if (target_dim <= 0 || static_cast<size_t>(target_dim) == v.size()) return v;
    const size_t n = static_cast<size_t>(target_dim);
    if (n > v.size()) return {};
    std::vector<float> out(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n));
    return l2_normalize(out) ? out : std::vector<float>{};
}
inline int64_t unix_now_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace simulacrum::memoria
