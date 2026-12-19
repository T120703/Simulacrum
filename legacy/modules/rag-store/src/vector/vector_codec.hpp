#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "rag-store/store_config.hpp"

namespace simulacrum::rag::detail {

inline size_t vector_raw_bytes(int32_t dim, VectorPrecision prec) {
    if (dim <= 0) return 0;
    const size_t d = static_cast<size_t>(dim);
    switch (prec) {
        case VectorPrecision::Float32: return d * sizeof(float);
        case VectorPrecision::Float16: return d * sizeof(uint16_t);
        case VectorPrecision::Int8:    return d * sizeof(int8_t);
    }
    return d * sizeof(float);
}

inline size_t bytes_per_slot_vector(int32_t dim, VectorPrecision prec) {
    const size_t base = vector_raw_bytes(dim, prec);
    return (prec == VectorPrecision::Int8) ? (base + sizeof(float)) : base;
}

inline uint16_t float_to_f16(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));

    const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
    const uint32_t exp_bits = (bits >> 23) & 0xFFu;
    const uint32_t mant = bits & 0x7FFFFFu;

    if (exp_bits == 0xFFu) {
        if (mant == 0) return static_cast<uint16_t>(sign | 0x7BFFu);
        return static_cast<uint16_t>(sign | 0x7E00u | (mant >> 13));
    }

    int32_t exp = static_cast<int32_t>(exp_bits) - 127 + 15;
    if (exp >= 31) {
        return static_cast<uint16_t>(sign | 0x7BFFu);
    }
    if (exp <= 0) {
        if (exp < -10) return sign;
        const uint32_t m = mant | 0x800000u;
        const int shift = 14 - exp;
        uint32_t half_m = m >> shift;
        const uint32_t rem = m & ((1u << shift) - 1u);
        const uint32_t half = 1u << (shift - 1);
        if (rem > half || (rem == half && (half_m & 1u))) {
            ++half_m;
        }
        return static_cast<uint16_t>(sign | half_m);
    }

    uint32_t rounded_mant = mant + 0x0FFFu + ((mant >> 13) & 1u);
    if (rounded_mant & 0x800000u) {
        rounded_mant = 0;
        ++exp;
        if (exp >= 31) return static_cast<uint16_t>(sign | 0x7BFFu);
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | (rounded_mant >> 13));
}

inline float f16_to_float(uint16_t h) {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp  = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;

    uint32_t bits = 0;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign;
        } else {
            float val = std::ldexp(static_cast<float>(mant), -24);
            return (h & 0x8000u) ? -val : val;
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }

    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

inline float quantize_int8(const float* src, int32_t dim, int8_t* dst) {
    float max_abs = 0.0f;
    for (int32_t i = 0; i < dim; ++i) {
        const float a = std::fabs(src[i]);
        if (a > max_abs) max_abs = a;
    }
    if (max_abs < 1e-12f) {
        std::fill_n(dst, dim, int8_t{0});
        return 1.0f;
    }
    const float scale = max_abs / 127.0f;
    const float inv_scale = 127.0f / max_abs;
    for (int32_t i = 0; i < dim; ++i) {
        long q = std::lround(src[i] * inv_scale);
        if (q < -127) q = -127;
        if (q > 127)  q = 127;
        dst[i] = static_cast<int8_t>(q);
    }
    return scale;
}

inline float score_f32(const float* q, const float* v, int32_t dim, DistanceMetric metric) {
    if (metric == DistanceMetric::DotProduct) {
        float dot = 0.0f;
        for (int32_t i = 0; i < dim; ++i) dot += q[i] * v[i];
        return dot;
    }
    if (metric == DistanceMetric::Euclidean) {
        float sq = 0.0f;
        for (int32_t i = 0; i < dim; ++i) {
            const float d = q[i] - v[i];
            sq += d * d;
        }
        return 1.0f / (1.0f + std::sqrt(sq));
    }
    float dot = 0.0f, nq = 0.0f, nv = 0.0f;
    for (int32_t i = 0; i < dim; ++i) {
        dot += q[i] * v[i];
        nq  += q[i] * q[i];
        nv  += v[i] * v[i];
    }
    const float denom = std::sqrt(nq) * std::sqrt(nv);
    return denom > 1e-12f ? (dot / denom) : 0.0f;
}

inline float score_f16(const float* q, const uint16_t* v, int32_t dim, DistanceMetric metric) {
    if (metric == DistanceMetric::DotProduct) {
        float dot = 0.0f;
        for (int32_t i = 0; i < dim; ++i) dot += q[i] * f16_to_float(v[i]);
        return dot;
    }
    if (metric == DistanceMetric::Euclidean) {
        float sq = 0.0f;
        for (int32_t i = 0; i < dim; ++i) {
            const float d = q[i] - f16_to_float(v[i]);
            sq += d * d;
        }
        return 1.0f / (1.0f + std::sqrt(sq));
    }
    float dot = 0.0f, nq = 0.0f, nv = 0.0f;
    for (int32_t i = 0; i < dim; ++i) {
        const float vf = f16_to_float(v[i]);
        dot += q[i] * vf;
        nq  += q[i] * q[i];
        nv  += vf * vf;
    }
    const float denom = std::sqrt(nq) * std::sqrt(nv);
    return denom > 1e-12f ? (dot / denom) : 0.0f;
}

inline float score_i8(const float* q, const int8_t* v, float scale, int32_t dim, DistanceMetric metric) {
    if (metric == DistanceMetric::DotProduct) {
        float dot = 0.0f;
        for (int32_t i = 0; i < dim; ++i) dot += q[i] * static_cast<float>(v[i]);
        return dot * scale;
    }
    if (metric == DistanceMetric::Euclidean) {
        float sq = 0.0f;
        for (int32_t i = 0; i < dim; ++i) {
            const float d = q[i] - (static_cast<float>(v[i]) * scale);
            sq += d * d;
        }
        return 1.0f / (1.0f + std::sqrt(sq));
    }
    float dot = 0.0f, nq = 0.0f, nv = 0.0f;
    for (int32_t i = 0; i < dim; ++i) {
        const float vf = static_cast<float>(v[i]);
        dot += q[i] * vf;
        nq  += q[i] * q[i];
        nv  += vf * vf;
    }
    const float denom = std::sqrt(nq) * std::sqrt(nv);
    return denom > 1e-12f ? (dot / denom) : 0.0f;
}

} // namespace simulacrum::rag::detail
