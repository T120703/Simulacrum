#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::memory {

enum class FingerprintMismatchPolicy : uint8_t {
    Reject,           // Gagal cepat saat open() bila fingerprint berubah/korup
    AutoRebuild,      // Hapus search_index/ lama & bangun ulang seluruh shard aktif
    ReadOnlyNoSearch  // DB utama & graf tetap bisa dibaca, search/write dikunci
};

inline const char* fingerprint_policy_name(FingerprintMismatchPolicy p) {
    switch (p) {
        case FingerprintMismatchPolicy::Reject:           return "reject";
        case FingerprintMismatchPolicy::AutoRebuild:      return "auto_rebuild";
        case FingerprintMismatchPolicy::ReadOnlyNoSearch: return "read_only_no_search";
    }
    return "reject";
}

enum class VectorPrecisionMode : uint8_t {
    Float32,
    Float16,
    Int8
};

inline const char* vector_precision_name(VectorPrecisionMode p) {
    switch (p) {
        case VectorPrecisionMode::Float32: return "float32";
        case VectorPrecisionMode::Float16: return "float16";
        case VectorPrecisionMode::Int8:    return "int8";
    }
    return "float16";
}

enum class DistanceMetricMode : uint8_t {
    Cosine,
    DotProduct,
    Euclidean
};

inline const char* distance_metric_name(DistanceMetricMode m) {
    switch (m) {
        case DistanceMetricMode::Cosine:     return "cosine";
        case DistanceMetricMode::DotProduct: return "dot";
        case DistanceMetricMode::Euclidean:  return "euclidean";
    }
    return "cosine";
}

struct MemoryConfig {
    // Lokasi folder penyimpanan utama (wajib absolute path atau dapat di-resolve)
    std::string storage_dir;

    // Daftar file atau folder JSON template hierarkis (kosong = pakai default LAM v2 built-in)
    std::vector<std::string> template_paths;

    // Kebijakan keamanan fingerprint embedding di level folder memory
    FingerprintMismatchPolicy fingerprint_policy = FingerprintMismatchPolicy::Reject;

    // Pengaturan indeks pencarian terpisah (RagStoreManager)
    VectorPrecisionMode vector_precision          = VectorPrecisionMode::Float16;
    DistanceMetricMode  distance_metric           = DistanceMetricMode::Cosine;
    size_t              search_total_ram_bytes    = 40ull * 1024ull * 1024ull;
    size_t              search_per_group_ram_bytes = 16ull * 1024ull * 1024ull;
    size_t              flush_threshold_ops       = 64;
    size_t              flush_threshold_bytes     = 1024ull * 1024ull;
    bool                auto_flush_on_close       = true;

    // Pengaturan SQLite (DB utama & shards)
    int32_t             sqlite_cache_kb           = 1024;
    int32_t             sqlite_busy_timeout_ms    = 3000;
    std::string         journal_mode              = "truncate"; // "truncate" | "wal"

    // Pengaturan Graf Asosiasi 2-Level Hierarchical CSR
    uint32_t            csr_partition_nodes       = 128; // jumlah node per partisi Level 1
    uint32_t            csr_max_chunk_edges       = 256; // batas maksimal edge per baris chunk Level 2
    uint32_t            csr_merge_threshold_edges = 96;  // ambang merge chunk bertetangga
    size_t              csr_chunk_cache_capacity  = 128; // jumlah chunk di-cache LRU di RAM

    // Kebijakan siklus hidup & pelupaan LAM v2
    int32_t             supersede_archive_depth   = 3;   // depth > N otomatis menjadi archived
    bool                enforce_epistemic_guard   = true;
    bool                auto_archive_orphan_episodes = true;
};

MemoryConfig load_memory_config(const std::string& json_path);
MemoryConfig parse_memory_config(const std::string& json_text);

} // namespace simulacrum::memory
