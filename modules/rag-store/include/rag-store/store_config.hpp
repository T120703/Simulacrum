#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace simulacrum::rag {

enum class VectorPrecision {
    Float32,
    Float16,
    Int8
};

inline const char* precision_name(VectorPrecision p) {
    switch (p) {
        case VectorPrecision::Float32: return "float32";
        case VectorPrecision::Float16: return "float16";
        case VectorPrecision::Int8:    return "int8";
    }
    return "float32";
}

enum class DistanceMetric {
    Cosine,
    DotProduct,
    Euclidean
};

inline const char* metric_name(DistanceMetric m) {
    switch (m) {
        case DistanceMetric::Cosine:     return "cosine";
        case DistanceMetric::DotProduct: return "dot";
        case DistanceMetric::Euclidean:  return "euclidean";
    }
    return "cosine";
}

enum class FullPolicy {
    Reject,
    EvictOldest
};

inline const char* full_policy_name(FullPolicy p) {
    switch (p) {
        case FullPolicy::Reject:      return "reject";
        case FullPolicy::EvictOldest: return "evict_oldest";
    }
    return "reject";
}

enum class StorageMode {
    Disk,
    EphemeralRam
};

inline const char* storage_mode_name(StorageMode m) {
    switch (m) {
        case StorageMode::Disk:         return "disk";
        case StorageMode::EphemeralRam: return "ephemeral_ram";
    }
    return "disk";
}

enum class JournalMode {
    Truncate,
    Wal
};

inline const char* journal_mode_name(JournalMode j) {
    switch (j) {
        case JournalMode::Truncate: return "truncate";
        case JournalMode::Wal:      return "wal";
    }
    return "truncate";
}

struct StoreConfig {
    StorageMode     storage_mode = StorageMode::Disk;
    std::string     db_path; // wajib absolute path untuk Disk; wajib kosong untuk EphemeralRam
    bool            lock_memory  = false; // aktifkan mlock / VirtualLock
    bool            strict_mlock = true;  // true = gagal open jika mlock ditolak OS; false = fallback

    int32_t         dimension = 0; // 0 = auto-lock saat insert pertama
    VectorPrecision precision = VectorPrecision::Float32;
    DistanceMetric  metric    = DistanceMetric::Cosine;
    std::string     space_id;

    // Anggaran RAM per database (Pola B)
    size_t          max_ram_bytes = 20ull * 1024ull * 1024ull;
    size_t          max_entries   = 0; // 0 = hitung otomatis dari max_ram_bytes
    FullPolicy      full_policy   = FullPolicy::Reject;

    // SQLite & Lazy Persistence (khusus StorageMode::Disk)
    int32_t         sqlite_cache_kb       = 1024;
    int32_t         sqlite_busy_timeout_ms = 3000;
    JournalMode     journal_mode          = JournalMode::Truncate;
    size_t          flush_threshold_ops   = 64;
    size_t          flush_threshold_bytes = 1024ull * 1024ull;
    bool            auto_flush_on_close   = true;
};

struct ManagerConfig {
    size_t      max_total_ram_bytes   = 40ull * 1024ull * 1024ull;
    bool        flush_on_evict        = true;
    bool        allow_ephemeral_evict = false; // default aman: store EphemeralRam tidak di-evict LRU
    StoreConfig default_store_config;
};

StoreConfig   load_store_config(const std::string& path, const StoreConfig& defaults = {});
ManagerConfig load_manager_config(const std::string& path);

} // namespace simulacrum::rag
