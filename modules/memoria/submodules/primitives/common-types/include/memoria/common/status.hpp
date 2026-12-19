#pragma once

#include <string>
#include <utility>

namespace simulacrum::memoria {

enum class MemoriaStatus {
    Success,
    ErrorInvalidConfig, ErrorNotOpen, ErrorDatabaseOpenFailed, ErrorAlreadyExists,
    ErrorNotFound, ErrorBusy, ErrorShutdown, ErrorDimensionMismatch,
    ErrorPrecisionMismatch, ErrorSpaceMismatch, ErrorDatabaseFull,
    ErrorMemoryBudgetExceeded, ErrorPinnedBudgetExceeded, ErrorMemoryLockFailed,
    ErrorTemplateNotFound, ErrorTemplateAbstract, ErrorTemplateInvalid,
    ErrorSectorNotFound, ErrorValidationFailed, ErrorEpistemicViolation,
    ErrorWriteGuardViolation, ErrorEmbeddingNotReady, ErrorEmbeddingFailed,
    ErrorEmbeddingMismatch, ErrorRerankerFailed, ErrorIndexCorrupted,
    ErrorReadOnly, ErrorGraphInvalid, ErrorStorageIo, ErrorInternal
};

inline const char* memoria_status_name(MemoriaStatus s) noexcept {
    switch (s) {
        case MemoriaStatus::Success: return "success";
        case MemoriaStatus::ErrorInvalidConfig: return "error_invalid_config";
        case MemoriaStatus::ErrorNotOpen: return "error_not_open";
        case MemoriaStatus::ErrorDatabaseOpenFailed: return "error_database_open_failed";
        case MemoriaStatus::ErrorAlreadyExists: return "error_already_exists";
        case MemoriaStatus::ErrorNotFound: return "error_not_found";
        case MemoriaStatus::ErrorBusy: return "error_busy";
        case MemoriaStatus::ErrorShutdown: return "error_shutdown";
        case MemoriaStatus::ErrorDimensionMismatch: return "error_dimension_mismatch";
        case MemoriaStatus::ErrorPrecisionMismatch: return "error_precision_mismatch";
        case MemoriaStatus::ErrorSpaceMismatch: return "error_space_mismatch";
        case MemoriaStatus::ErrorDatabaseFull: return "error_database_full";
        case MemoriaStatus::ErrorMemoryBudgetExceeded: return "error_memory_budget_exceeded";
        case MemoriaStatus::ErrorPinnedBudgetExceeded: return "error_pinned_budget_exceeded";
        case MemoriaStatus::ErrorMemoryLockFailed: return "error_memory_lock_failed";
        case MemoriaStatus::ErrorTemplateNotFound: return "error_template_not_found";
        case MemoriaStatus::ErrorTemplateAbstract: return "error_template_abstract";
        case MemoriaStatus::ErrorTemplateInvalid: return "error_template_invalid";
        case MemoriaStatus::ErrorSectorNotFound: return "error_sector_not_found";
        case MemoriaStatus::ErrorValidationFailed: return "error_validation_failed";
        case MemoriaStatus::ErrorEpistemicViolation: return "error_epistemic_violation";
        case MemoriaStatus::ErrorWriteGuardViolation: return "error_write_guard_violation";
        case MemoriaStatus::ErrorEmbeddingNotReady: return "error_embedding_not_ready";
        case MemoriaStatus::ErrorEmbeddingFailed: return "error_embedding_failed";
        case MemoriaStatus::ErrorEmbeddingMismatch: return "error_embedding_mismatch";
        case MemoriaStatus::ErrorRerankerFailed: return "error_reranker_failed";
        case MemoriaStatus::ErrorIndexCorrupted: return "error_index_corrupted";
        case MemoriaStatus::ErrorReadOnly: return "error_read_only";
        case MemoriaStatus::ErrorGraphInvalid: return "error_graph_invalid";
        case MemoriaStatus::ErrorStorageIo: return "error_storage_io";
        case MemoriaStatus::ErrorInternal: return "error_internal";
    }
    return "unknown";
}

template <typename T>
struct Result {
    T value{};
    MemoriaStatus status = MemoriaStatus::Success;
    std::string error_message;
    bool ok() const noexcept { return status == MemoriaStatus::Success; }
    explicit operator bool() const noexcept { return ok(); }
    static Result success(T v) { return {std::move(v), MemoriaStatus::Success, {}}; }
    static Result error(MemoriaStatus s, std::string msg) { return {T{}, s, std::move(msg)}; }
};

template <>
struct Result<void> {
    MemoriaStatus status = MemoriaStatus::Success;
    std::string error_message;
    bool ok() const noexcept { return status == MemoriaStatus::Success; }
    explicit operator bool() const noexcept { return ok(); }
    static Result success() { return {MemoriaStatus::Success, {}}; }
    static Result error(MemoriaStatus s, std::string msg) { return {s, std::move(msg)}; }
};

} // namespace simulacrum::memoria
