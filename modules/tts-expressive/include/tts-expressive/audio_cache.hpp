#pragma once

#include "tts-expressive/tts_types.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::tts {

namespace adpcm {
std::vector<uint8_t> encode_f32(const float* samples, size_t count, int32_t sample_rate);
bool                 decode_to_f32(const std::vector<uint8_t>& blob,
                                   std::vector<float>& out_samples,
                                   int32_t& out_sample_rate);
} // namespace adpcm

struct CacheStats {
    size_t   entry_count = 0;
    uint64_t total_bytes = 0;
    uint64_t hits        = 0;
    uint64_t misses      = 0;
};

class AudioCache {
public:
    AudioCache() = default;
    ~AudioCache();

    AudioCache(const AudioCache&) = delete;
    AudioCache& operator=(const AudioCache&) = delete;

    bool open(const CacheConfig& cfg, std::string& err_out);
    void close();
    bool is_open() const;

    static std::string make_key(const ClausePlan& clause, const std::string& voice_id);

    bool get(const std::string& key, std::vector<float>& out_samples, int32_t& out_sample_rate);
    bool put(const std::string& key, const float* samples, size_t count, int32_t sample_rate);

    CacheStats stats() const;
    void       clear();

private:
    void evict_lru_locked();

    mutable std::mutex mutex_;
    CacheConfig        cfg_;
    sqlite3*           db_     = nullptr;
    uint64_t           hits_   = 0;
    uint64_t           misses_ = 0;
};

} // namespace simulacrum::tts
