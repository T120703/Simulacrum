#pragma once

#include <string>
#include <utility>

namespace simulacrum::machina {

enum class OperationStatus {
    Success,
    ErrorInvalidConfig,
    ErrorInvalidInput,
    ErrorModelNotFound,
    ErrorModelLoadFailed,
    ErrorContextCreateFailed,
    ErrorNotReady,
    ErrorShutdown,
    ErrorTokenLimit,
    ErrorBackendNotAvailable,
    ErrorUnsupportedModality,
    ErrorUnsupportedFeature,
    ErrorBusy,
    ErrorTimeout,
    ErrorInternal
};

inline const char* operation_status_name(OperationStatus s) noexcept {
    switch (s) {
        case OperationStatus::Success: return "success";
        case OperationStatus::ErrorInvalidConfig: return "error_invalid_config";
        case OperationStatus::ErrorInvalidInput: return "error_invalid_input";
        case OperationStatus::ErrorModelNotFound: return "error_model_not_found";
        case OperationStatus::ErrorModelLoadFailed: return "error_model_load_failed";
        case OperationStatus::ErrorContextCreateFailed: return "error_context_create_failed";
        case OperationStatus::ErrorNotReady: return "error_not_ready";
        case OperationStatus::ErrorShutdown: return "error_shutdown";
        case OperationStatus::ErrorTokenLimit: return "error_token_limit";
        case OperationStatus::ErrorBackendNotAvailable: return "error_backend_not_available";
        case OperationStatus::ErrorUnsupportedModality: return "error_unsupported_modality";
        case OperationStatus::ErrorUnsupportedFeature: return "error_unsupported_feature";
        case OperationStatus::ErrorBusy: return "error_busy";
        case OperationStatus::ErrorTimeout: return "error_timeout";
        case OperationStatus::ErrorInternal: return "error_internal";
    }
    return "unknown";
}

enum class FinishReason { Unknown, EOG, Length, StopString, ContextLimit, Cancelled };

inline const char* finish_reason_name(FinishReason r) noexcept {
    switch (r) {
        case FinishReason::EOG: return "stop";
        case FinishReason::Length: return "length";
        case FinishReason::StopString: return "stop_string";
        case FinishReason::ContextLimit: return "context_limit";
        case FinishReason::Cancelled: return "cancelled";
        default: return "unknown";
    }
}

template <typename T>
struct Result {
    T value{};
    OperationStatus status = OperationStatus::Success;
    std::string error_message;

    bool ok() const noexcept { return status == OperationStatus::Success; }
    explicit operator bool() const noexcept { return ok(); }

    static Result success(T v) { return Result{std::move(v), OperationStatus::Success, {}}; }
    static Result error(OperationStatus s, std::string msg) {
        return Result{T{}, s, std::move(msg)};
    }
};

} // namespace simulacrum::machina
