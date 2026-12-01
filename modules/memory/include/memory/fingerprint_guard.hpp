#pragma once

#include "memory/embedding_adapter.hpp"
#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::memory {

struct FingerprintManifest {
    int32_t                  schema_version   = 1;
    std::string              status           = "ready"; // "ready" | "rebuilding"
    uint64_t                 index_generation = 1;
    EmbeddingIdentityInfo    embedding;
    std::string              embedding_hash;
    VectorPrecisionMode      precision        = VectorPrecisionMode::Float16;
    DistanceMetricMode       metric           = DistanceMetricMode::Cosine;
    std::vector<std::string> groups;
    std::string              checksum;
};

enum class FingerprintCheckState : uint8_t {
    FreshDirectory,      // Belum ada manifest & search_index/ kosong -> siap inisialisasi
    Matched,             // Fingerprint & konfigurasi cocok 100% + status ready
    Mismatch,            // Ada perbedaan model / dimensi / pooling / precision / metric / groups
    InterruptedRebuild,  // Status "rebuilding" -> crash di tengah rebuild sebelumnya
    MissingOrCorrupted   // Manifest hilang/korup padahal search_index/ berisi file
};

struct FingerprintCheckResult {
    FingerprintCheckState state = FingerprintCheckState::FreshDirectory;
    std::string           detail;
    FingerprintManifest   existing;
};

// Pengelola keamanan fingerprint embedding terpusat di level folder <storage_dir>/.
class FingerprintGuard {
public:
    explicit FingerprintGuard(std::string storage_dir);

    std::string manifest_path() const;
    std::string search_index_dir() const;

    // Bangun manifest target dari embedder + config + daftar grup searchable
    static FingerprintManifest build_expected(const EmbeddingIdentityInfo& identity,
                                              const MemoryConfig& config,
                                              std::vector<std::string> searchable_groups,
                                              uint64_t generation = 1,
                                              const std::string& status = "ready");

    // Verifikasi folder sebelum RagStoreManager membuka satu pun file search_index/
    FingerprintCheckResult verify(const FingerprintManifest& expected) const;

    // Tulis manifest secara atomik (.tmp + rename)
    Result<void> write_atomic(const FingerprintManifest& manifest) const;

    // Helper 2-fase untuk rebuild aman terhadap crash
    Result<void> begin_rebuild(const FingerprintManifest& target, uint64_t next_generation) const;
    Result<void> finish_rebuild(const FingerprintManifest& target, uint64_t generation) const;

    static std::string compute_fnv1a64_hex(const std::string& data);

private:
    static std::string compute_manifest_checksum(const FingerprintManifest& m);
    bool has_any_search_index_files() const;

    std::string storage_dir_;
};

} // namespace simulacrum::memory
