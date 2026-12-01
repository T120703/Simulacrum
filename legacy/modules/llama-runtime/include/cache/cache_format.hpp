#pragma once
#include "llama.h"
#include <cstdint>
#include <string>
#include <vector>
#include <iostream>
#include <sstream>
#include <iomanip>

namespace agent::cache {

// Magic Header biner: 'LAPC' (Llama Agent Prompt Cache)
constexpr uint32_t CACHE_MAGIC   = 0x4c415043u;
constexpr uint32_t CACHE_VERSION = 2;

// FNV-1a 64-bit Checksum Generator
inline uint64_t fnv1a_64(const uint8_t* data, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

inline std::string hash_to_hex(uint64_t hash) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << hash;
    return out.str();
}

// Helper I/O Biner
template <typename T> 
inline bool write_binary(std::ostream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
    return static_cast<bool>(out);
}

template <typename T> 
inline bool read_binary(std::istream& in, T& value) {
    in.read(reinterpret_cast<char*>(&value), sizeof(T));
    return static_cast<bool>(in);
}


inline bool write_string(std::ostream& out, const std::string& str, size_t max_len = 8192) {
    if (str.size() > max_len) return false;
    uint32_t len = static_cast<uint32_t>(str.size());
    if (!write_binary(out, len)) return false;
    if (len > 0) {
        out.write(str.data(), len);
    }
    return static_cast<bool>(out);
}

inline bool read_string(std::istream& in, std::string& str, size_t max_len = 8192) {
    uint32_t len = 0;
    if (!read_binary(in, len) || len > max_len) return false;
    str.resize(len);
    if (len > 0) {
        in.read(&str[0], len);
    }
    return static_cast<bool>(in);
}

} // namespace agent::cache