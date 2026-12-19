#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/common/status.hpp"
#include "memoria/embedding/embedding_adapter.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::memoria {

enum class FingerprintMismatchPolicy : uint8_t { Reject = 0, AutoRebuild, ReadOnlyNoSearch, LexicalFallback };
inline const char* fingerprint_policy_name(FingerprintMismatchPolicy p) noexcept {
    switch (p) {
        case FingerprintMismatchPolicy::Reject: return "reject";
        case FingerprintMismatchPolicy::AutoRebuild: return "auto_rebuild";
        case FingerprintMismatchPolicy::ReadOnlyNoSearch: return "read_only_no_search";
        case FingerprintMismatchPolicy::LexicalFallback: return "lexical_fallback";
    }
    return "reject";
}
inline bool parse_fingerprint_policy(const std::string& s, FingerprintMismatchPolicy& p) noexcept {
    if (s == "reject") p = FingerprintMismatchPolicy::Reject;
    else if (s == "auto_rebuild") p = FingerprintMismatchPolicy::AutoRebuild;
    else if (s == "read_only_no_search") p = FingerprintMismatchPolicy::ReadOnlyNoSearch;
    else if (s == "lexical_fallback") p = FingerprintMismatchPolicy::LexicalFallback;
    else return false;
    return true;
}

struct FingerprintManifest {
    int32_t schema_version = 1;
    std::string status = "ready";
    uint64_t index_generation = 1;
    EmbeddingIdentityInfo embedding;
    std::string embedding_hash;
    VectorPrecision precision = VectorPrecision::Float16;
    DistanceMetric metric = DistanceMetric::Cosine;
    std::vector<std::string> sectors;
    std::string checksum;
};

enum class FingerprintCheckState : uint8_t {
    FreshDirectory, Matched, Mismatch, InterruptedRebuild, MissingOrCorrupted
};
struct FingerprintCheckResult {
    FingerprintCheckState state = FingerprintCheckState::FreshDirectory;
    std::string detail;
    FingerprintManifest existing;
};

class FingerprintGuard {
public:
    explicit FingerprintGuard(std::string storage_dir, std::string search_index_subdir = "search_index");
    std::string manifest_path() const;
    std::string search_index_dir() const;
    static FingerprintManifest build_expected(const EmbeddingIdentityInfo& identity,
                                               VectorPrecision precision,
                                               DistanceMetric metric,
                                               std::vector<std::string> searchable_sectors,
                                               uint64_t generation = 1,
                                               const std::string& status = "ready");
    FingerprintCheckResult verify(const FingerprintManifest& expected) const;
    Result<void> write_atomic(const FingerprintManifest& manifest) const;
    Result<void> begin_rebuild(const FingerprintManifest& target, uint64_t next_generation) const;
    Result<void> finish_rebuild(const FingerprintManifest& target, uint64_t generation) const;
    static std::string compute_fnv1a64_hex(const std::string& data);
    static std::string short_space_hash(const EmbeddingIdentityInfo& identity,
                                        VectorPrecision precision,
                                        DistanceMetric metric);
private:
    static std::string compute_manifest_checksum(const FingerprintManifest& manifest);
    bool has_any_vector_index_files() const;
    std::string storage_dir_;
    std::string search_index_subdir_;
};

} // namespace simulacrum::memoria
