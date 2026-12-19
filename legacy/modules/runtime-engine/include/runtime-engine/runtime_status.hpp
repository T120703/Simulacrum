#pragma once

#include <string>

namespace simulacrum::engine {

enum class RuntimeStatus {
    Uninitialized,
    Loading,
    Ready,
    Busy,
    Error,
    Shutdown
};

inline const char* status_name(RuntimeStatus s) {
    switch (s) {
        case RuntimeStatus::Uninitialized: return "uninitialized";
        case RuntimeStatus::Loading:       return "loading";
        case RuntimeStatus::Ready:         return "ready";
        case RuntimeStatus::Busy:          return "busy";
        case RuntimeStatus::Error:         return "error";
        case RuntimeStatus::Shutdown:      return "shutdown";
    }
    return "unknown";
}

enum class OperationStatus {
    Success,
    ErrorInvalidConfig,
    ErrorModelNotFound,
    ErrorModelLoadFailed,
    ErrorContextCreateFailed,
    ErrorNotReady,
    ErrorShutdown,
    ErrorTokenLimit,
    ErrorEmbeddingNotSupported,
    ErrorBusy,      // Antrean penuh / sistem sibuk
    ErrorTimeout,   // Timeout saat menunggu giliran di antrean
    ErrorBackendNotAvailable,   // Backend tidak terkompilasi / tidak ditemukan
    ErrorUnsupportedModality,   // Backend ada, tetapi tidak mendukung modality ini
    ErrorInvalidInput,          // Input audio/teks tidak valid
    ErrorInternal
};

inline const char* operation_status_name(OperationStatus s) {
    switch (s) {
        case OperationStatus::Success:                  return "success";
        case OperationStatus::ErrorInvalidConfig:       return "error_invalid_config";
        case OperationStatus::ErrorModelNotFound:       return "error_model_not_found";
        case OperationStatus::ErrorModelLoadFailed:     return "error_model_load_failed";
        case OperationStatus::ErrorContextCreateFailed: return "error_context_create_failed";
        case OperationStatus::ErrorNotReady:            return "error_not_ready";
        case OperationStatus::ErrorShutdown:            return "error_shutdown";
        case OperationStatus::ErrorTokenLimit:          return "error_token_limit";
        case OperationStatus::ErrorEmbeddingNotSupported: return "error_embedding_not_supported";
        case OperationStatus::ErrorBusy:                return "error_busy";
        case OperationStatus::ErrorTimeout:             return "error_timeout";
        case OperationStatus::ErrorBackendNotAvailable:  return "error_backend_not_available";
        case OperationStatus::ErrorUnsupportedModality:  return "error_unsupported_modality";
        case OperationStatus::ErrorInvalidInput:         return "error_invalid_input";
        case OperationStatus::ErrorInternal:            return "error_internal";
    }
    return "unknown";
}

template<typename T>
struct Result {
    T               value;
    OperationStatus status = OperationStatus::Success;
    std::string     error_message;

    bool ok() const { return status == OperationStatus::Success; }
    explicit operator bool() const { return ok(); }

    static Result success(T v) {
        return {std::move(v), OperationStatus::Success, ""};
    }
    static Result error(OperationStatus s, std::string msg) {
        return {T{}, s, std::move(msg)};
    }
};

} // namespace simulacrum::engine