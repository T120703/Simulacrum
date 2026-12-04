#include "tts-expressive/audio_cache.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace simulacrum::tts {

namespace fs = std::filesystem;

namespace adpcm {

namespace {
constexpr int kIndexTable[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

constexpr int kStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

#pragma pack(push, 1)
struct AdpcmHeader {
    char     magic[4];
    int32_t  sample_rate;
    uint32_t num_samples;
    int16_t  init_pred;
    uint8_t  init_index;
    uint8_t  reserved;
};
#pragma pack(pop)

inline int16_t f32_to_i16(float x) {
    const float clamped = std::clamp(x, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lrintf(clamped * 32767.0f));
}
} // namespace

std::vector<uint8_t> encode_f32(const float* samples, size_t count, int32_t sample_rate) {
    std::vector<uint8_t> out;
    if (!samples || count == 0 || sample_rate <= 0) return out;

    AdpcmHeader hdr{};
    std::memcpy(hdr.magic, "TADP", 4);
    hdr.sample_rate = sample_rate;
    hdr.num_samples = static_cast<uint32_t>(count);
    hdr.init_pred   = f32_to_i16(samples[0]);
    hdr.init_index  = 0;

    const size_t payload_bytes = count / 2;
    out.resize(sizeof(AdpcmHeader) + payload_bytes);
    std::memcpy(out.data(), &hdr, sizeof(AdpcmHeader));

    int predictor  = hdr.init_pred;
    int step_index = 0;

    uint8_t* dst = out.data() + sizeof(AdpcmHeader);
    for (size_t i = 1; i < count; ++i) {
        const int sample = f32_to_i16(samples[i]);
        int step = kStepTable[step_index];
        int diff = sample - predictor;
        int nibble = 0;
        if (diff < 0) {
            nibble = 8;
            diff = -diff;
        }
        int delta = step >> 3;
        if (diff >= step) { nibble |= 4; diff -= step; delta += step; }
        step >>= 1;
        if (diff >= step) { nibble |= 2; diff -= step; delta += step; }
        step >>= 1;
        if (diff >= step) { nibble |= 1; delta += step; }

        if (nibble & 8) predictor -= delta;
        else            predictor += delta;
        predictor = std::clamp(predictor, -32768, 32767);

        step_index = std::clamp(step_index + kIndexTable[nibble], 0, 88);

        const size_t idx = (i - 1) >> 1;
        if (((i - 1) & 1u) == 0u) dst[idx] = static_cast<uint8_t>(nibble & 0x0F);
        else                      dst[idx] |= static_cast<uint8_t>((nibble & 0x0F) << 4);
    }
    return out;
}

bool decode_to_f32(const std::vector<uint8_t>& blob,
                   std::vector<float>& out_samples,
                   int32_t& out_sample_rate) {
    if (blob.size() < sizeof(AdpcmHeader)) return false;
    AdpcmHeader hdr{};
    std::memcpy(&hdr, blob.data(), sizeof(AdpcmHeader));
    if (std::memcmp(hdr.magic, "TADP", 4) != 0 || hdr.sample_rate <= 0 || hdr.num_samples == 0) {
        return false;
    }
    const size_t expected_payload = hdr.num_samples / 2;
    if (blob.size() < sizeof(AdpcmHeader) + expected_payload) return false;

    out_sample_rate = hdr.sample_rate;
    out_samples.resize(hdr.num_samples);
    out_samples[0] = static_cast<float>(hdr.init_pred) / 32768.0f;

    int predictor  = hdr.init_pred;
    int step_index = std::clamp(static_cast<int>(hdr.init_index), 0, 88);
    const uint8_t* src = blob.data() + sizeof(AdpcmHeader);

    for (uint32_t i = 1; i < hdr.num_samples; ++i) {
        const uint8_t byte   = src[(i - 1) >> 1];
        const int     nibble = (((i - 1) & 1u) == 0u) ? (byte & 0x0F) : ((byte >> 4) & 0x0F);
        int step = kStepTable[step_index];
        int delta = step >> 3;
        if (nibble & 4) delta += step;
        if (nibble & 2) delta += (step >> 1);
        if (nibble & 1) delta += (step >> 2);

        if (nibble & 8) predictor -= delta;
        else            predictor += delta;
        predictor = std::clamp(predictor, -32768, 32767);
        step_index = std::clamp(step_index + kIndexTable[nibble], 0, 88);

        out_samples[i] = static_cast<float>(predictor) / 32768.0f;
    }
    return true;
}

} // namespace adpcm

namespace {
int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

uint64_t fnv1a_64(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}
} // namespace

AudioCache::~AudioCache() {
    close();
}

bool AudioCache::open(const CacheConfig& cfg, std::string& err_out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    cfg_ = cfg;
    if (!cfg_.enabled) return true;

    std::error_code ec;
    fs::create_directories(cfg_.cache_dir, ec);
    if (ec) {
        err_out = "Gagal buat cache_dir TTS: " + ec.message();
        return false;
    }

    const std::string db_path = (fs::path(cfg_.cache_dir) / "tts_cache.sqlite").string();
    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &raw,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK || !raw) {
        err_out = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 gagal";
        if (raw) sqlite3_close_v2(raw);
        return false;
    }
    sqlite3_busy_timeout(raw, 2000);

    const char* ddl =
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA journal_mode = TRUNCATE;"
        "CREATE TABLE IF NOT EXISTS tts_cache ("
        "  cache_key    TEXT PRIMARY KEY,"
        "  file_name    TEXT NOT NULL,"
        "  sample_rate  INTEGER NOT NULL,"
        "  byte_size    INTEGER NOT NULL,"
        "  hit_count    INTEGER NOT NULL DEFAULT 1,"
        "  last_used_at INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_tts_lru ON tts_cache(last_used_at ASC);";

    char* errmsg = nullptr;
    if (sqlite3_exec(raw, ddl, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        err_out = errmsg ? errmsg : "Gagal buat tabel tts_cache";
        sqlite3_free(errmsg);
        sqlite3_close_v2(raw);
        return false;
    }
    db_ = raw;
    return true;
}

void AudioCache::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

bool AudioCache::is_open() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_ != nullptr;
}

std::string AudioCache::make_key(const ClausePlan& clause, const std::string& voice_id) {
    const int speed_bucket = static_cast<int>(std::lrintf(clause.speed * 20.0f));
    const std::string raw = voice_id + "|sid=" + std::to_string(clause.speaker_id) +
                            "|st=" + expression_style_name(clause.style) +
                            "|spd=" + std::to_string(speed_bucket) + "|" +
                            clause.normalized_key;
    std::ostringstream oss;
    oss << std::hex << std::setw(16) << std::setfill('0') << fnv1a_64(raw)
        << "_" << std::dec << clause.normalized_key.size();
    return oss.str();
}

bool AudioCache::get(const std::string& key,
                     std::vector<float>& out_samples,
                     int32_t& out_sample_rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled || !db_) { ++misses_; return false; }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT file_name, sample_rate FROM tts_cache WHERE cache_key = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        ++misses_;
        return false;
    }
    sqlite3_bind_text(stmt, 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);

    std::string fname;
    int32_t sr = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* p = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (p) fname = p;
        sr = sqlite3_column_int(stmt, 1);
    }
    sqlite3_finalize(stmt);

    if (fname.empty()) { ++misses_; return false; }

    const fs::path fpath = fs::path(cfg_.cache_dir) / fname;
    std::ifstream ifs(fpath, std::ios::binary);
    if (!ifs) {
        sqlite3_stmt* del = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM tts_cache WHERE cache_key = ?;",
                               -1, &del, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(del, 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
            sqlite3_step(del);
            sqlite3_finalize(del);
        }
        ++misses_;
        return false;
    }

    std::vector<uint8_t> blob((std::istreambuf_iterator<char>(ifs)),
                              std::istreambuf_iterator<char>());
    bool decoded = false;
    if (blob.size() >= 4 && std::memcmp(blob.data(), "TADP", 4) == 0) {
        decoded = adpcm::decode_to_f32(blob, out_samples, out_sample_rate);
    } else if (sr > 0 && blob.size() % sizeof(int16_t) == 0 && !blob.empty()) {
        const size_t n = blob.size() / sizeof(int16_t);
        out_samples.resize(n);
        const int16_t* p16 = reinterpret_cast<const int16_t*>(blob.data());
        for (size_t i = 0; i < n; ++i) out_samples[i] = static_cast<float>(p16[i]) / 32768.0f;
        out_sample_rate = sr;
        decoded = true;
    }

    if (!decoded) { ++misses_; return false; }

    sqlite3_stmt* upd = nullptr;
    if (sqlite3_prepare_v2(db_,
                           "UPDATE tts_cache SET hit_count = hit_count + 1, last_used_at = ? "
                           "WHERE cache_key = ?;",
                           -1, &upd, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(upd, 1, now_ms());
        sqlite3_bind_text(upd, 2, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
        sqlite3_step(upd);
        sqlite3_finalize(upd);
    }
    ++hits_;
    return true;
}

bool AudioCache::put(const std::string& key, const float* samples, size_t count, int32_t sample_rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled || !db_ || !samples || count == 0 || sample_rate <= 0) return false;

    std::vector<uint8_t> blob;
    std::string ext = ".adpcm";
    if (cfg_.compress_adpcm) {
        blob = adpcm::encode_f32(samples, count, sample_rate);
    } else {
        ext = ".pcm16";
        blob.resize(count * sizeof(int16_t));
        int16_t* dst = reinterpret_cast<int16_t*>(blob.data());
        for (size_t i = 0; i < count; ++i) {
            dst[i] = static_cast<int16_t>(std::lrintf(std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f));
        }
    }
    if (blob.empty()) return false;

    const std::string fname = key + ext;
    const fs::path fpath = fs::path(cfg_.cache_dir) / fname;
    {
        std::ofstream ofs(fpath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(reinterpret_cast<const char*>(blob.data()),
                  static_cast<std::streamsize>(blob.size()));
        if (!ofs) return false;
    }

    sqlite3_stmt* ins = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO tts_cache(cache_key, file_name, sample_rate, byte_size, hit_count, last_used_at) "
        "VALUES (?, ?, ?, ?, 1, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &ins, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(ins, 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(ins, 2, fname.c_str(), static_cast<int>(fname.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(ins, 3, sample_rate);
    sqlite3_bind_int64(ins, 4, static_cast<int64_t>(blob.size()));
    sqlite3_bind_int64(ins, 5, now_ms());
    const int rc = sqlite3_step(ins);
    sqlite3_finalize(ins);
    if (rc != SQLITE_DONE) return false;

    evict_lru_locked();
    return true;
}

void AudioCache::evict_lru_locked() {
    if (!db_ || cfg_.max_bytes == 0) return;

    sqlite3_stmt* sum_st = nullptr;
    uint64_t total = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(SUM(byte_size), 0) FROM tts_cache;",
                           -1, &sum_st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(sum_st) == SQLITE_ROW) {
            total = static_cast<uint64_t>(sqlite3_column_int64(sum_st, 0));
        }
        sqlite3_finalize(sum_st);
    }
    if (total <= cfg_.max_bytes) return;

    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT cache_key, file_name, byte_size FROM tts_cache ORDER BY last_used_at ASC;",
                           -1, &q, nullptr) != SQLITE_OK) return;

    std::vector<std::pair<std::string, std::string>> to_del;
    while (total > cfg_.max_bytes && sqlite3_step(q) == SQLITE_ROW) {
        const char* k = reinterpret_cast<const char*>(sqlite3_column_text(q, 0));
        const char* f = reinterpret_cast<const char*>(sqlite3_column_text(q, 1));
        const uint64_t b = static_cast<uint64_t>(sqlite3_column_int64(q, 2));
        if (k && f) {
            to_del.emplace_back(k, f);
            total = (b >= total) ? 0 : (total - b);
        }
    }
    sqlite3_finalize(q);

    std::error_code ec;
    for (const auto& [k, f] : to_del) {
        fs::remove(fs::path(cfg_.cache_dir) / f, ec);
        sqlite3_stmt* del = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM tts_cache WHERE cache_key = ?;",
                               -1, &del, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(del, 1, k.c_str(), static_cast<int>(k.size()), SQLITE_TRANSIENT);
            sqlite3_step(del);
            sqlite3_finalize(del);
        }
    }
}

CacheStats AudioCache::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    CacheStats st;
    st.hits   = hits_;
    st.misses = misses_;
    if (!db_) return st;

    sqlite3_stmt* q = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*), COALESCE(SUM(byte_size), 0) FROM tts_cache;",
                           -1, &q, nullptr) == SQLITE_OK) {
        if (sqlite3_step(q) == SQLITE_ROW) {
            st.entry_count = static_cast<size_t>(sqlite3_column_int64(q, 0));
            st.total_bytes = static_cast<uint64_t>(sqlite3_column_int64(q, 1));
        }
        sqlite3_finalize(q);
    }
    return st;
}

void AudioCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return;
    sqlite3_stmt* q = nullptr;
    std::error_code ec;
    if (sqlite3_prepare_v2(db_, "SELECT file_name FROM tts_cache;", -1, &q, nullptr) == SQLITE_OK) {
        while (sqlite3_step(q) == SQLITE_ROW) {
            const char* f = reinterpret_cast<const char*>(sqlite3_column_text(q, 0));
            if (f) fs::remove(fs::path(cfg_.cache_dir) / f, ec);
        }
        sqlite3_finalize(q);
    }
    sqlite3_exec(db_, "DELETE FROM tts_cache;", nullptr, nullptr, nullptr);
    hits_   = 0;
    misses_ = 0;
}

} // namespace simulacrum::tts
