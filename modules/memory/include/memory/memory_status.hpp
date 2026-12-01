#pragma once

#include <string>
#include <utility>

namespace simulacrum::memory {

enum class MemoryStatus {
    Success,
    ErrorInvalidConfig,
    ErrorNotOpen,
    ErrorAlreadyExists,
    ErrorNotFound,
    ErrorTemplateNotFound,
    ErrorTemplateAbstract,
    ErrorTemplateInvalid,
    ErrorValidationFailed,
    ErrorEpistemicViolation,
    ErrorEmbeddingNotReady,
    ErrorEmbeddingFailed,
    ErrorEmbeddingMismatch,
    ErrorIndexCorrupted,
    ErrorReadOnly,
    ErrorGraphInvalid,
    ErrorStorageIo,
    ErrorInternal
};

inline const char* memory_status_name(MemoryStatus s) {
    switch (s) {
        case MemoryStatus::Success:                 return "success";
        case MemoryStatus::ErrorInvalidConfig:      return "error_invalid_config";
        case MemoryStatus::ErrorNotOpen:            return "error_not_open";
        case MemoryStatus::ErrorAlreadyExists:      return "error_already_exists";
        case MemoryStatus::ErrorNotFound:           return "error_not_found";
        case MemoryStatus::ErrorTemplateNotFound:   return "error_template_not_found";
        case MemoryStatus::ErrorTemplateAbstract:   return "error_template_abstract";
        case MemoryStatus::ErrorTemplateInvalid:    return "error_template_invalid";
        case MemoryStatus::ErrorValidationFailed:   return "error_validation_failed";
        case MemoryStatus::ErrorEpistemicViolation: return "error_epistemic_violation";
        case MemoryStatus::ErrorEmbeddingNotReady:  return "error_embedding_not_ready";
        case MemoryStatus::ErrorEmbeddingFailed:    return "error_embedding_failed";
        case MemoryStatus::ErrorEmbeddingMismatch:  return "error_embedding_mismatch";
        case MemoryStatus::ErrorIndexCorrupted:     return "error_index_corrupted";
        case MemoryStatus::ErrorReadOnly:           return "error_read_only";
        case MemoryStatus::ErrorGraphInvalid:       return "error_graph_invalid";
        case MemoryStatus::ErrorStorageIo:          return "error_storage_io";
        case MemoryStatus::ErrorInternal:           return "error_internal";
    }
    return "unknown";
}

template <typename T>
struct Result {
    T            value{};
    MemoryStatus status = MemoryStatus::Success;
    std::string  error_message;

    bool ok() const noexcept { return status == MemoryStatus::Success; }
    explicit operator bool() const noexcept { return ok(); }

    static Result success(T v) {
        return {std::move(v), MemoryStatus::Success, ""};
    }
    static Result error(MemoryStatus s, std::string msg) {
        return {T{}, s, std::move(msg)};
    }
};

template <>
struct Result<void> {
    MemoryStatus status = MemoryStatus::Success;
    std::string  error_message;

    bool ok() const noexcept { return status == MemoryStatus::Success; }
    explicit operator bool() const noexcept { return ok(); }

    static Result success() {
        return {MemoryStatus::Success, ""};
    }
    static Result error(MemoryStatus s, std::string msg) {
        return {s, std::move(msg)};
    }
};

} // namespace simulacrum::memory
