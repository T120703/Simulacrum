#pragma once

#include <string>
#include <utility>

namespace simulacrum::rag {

enum class StoreStatus {
    Success,
    ErrorInvalidConfig,
    ErrorNotOpen,
    ErrorDatabaseOpenFailed,
    ErrorDimensionMismatch,
    ErrorPrecisionMismatch,
    ErrorSpaceMismatch,
    ErrorDatabaseFull,
    ErrorMemoryBudgetExceeded,
    ErrorMemoryLockFailed,
    ErrorNotFound,
    ErrorBusy,
    ErrorShutdown,
    ErrorIo,
    ErrorInternal
};

inline const char* store_status_name(StoreStatus s) {
    switch (s) {
        case StoreStatus::Success:                   return "success";
        case StoreStatus::ErrorInvalidConfig:        return "error_invalid_config";
        case StoreStatus::ErrorNotOpen:              return "error_not_open";
        case StoreStatus::ErrorDatabaseOpenFailed:   return "error_database_open_failed";
        case StoreStatus::ErrorDimensionMismatch:    return "error_dimension_mismatch";
        case StoreStatus::ErrorPrecisionMismatch:    return "error_precision_mismatch";
        case StoreStatus::ErrorSpaceMismatch:        return "error_space_mismatch";
        case StoreStatus::ErrorDatabaseFull:         return "error_database_full";
        case StoreStatus::ErrorMemoryBudgetExceeded: return "error_memory_budget_exceeded";
        case StoreStatus::ErrorMemoryLockFailed:     return "error_memory_lock_failed";
        case StoreStatus::ErrorNotFound:             return "error_not_found";
        case StoreStatus::ErrorBusy:                 return "error_busy";
        case StoreStatus::ErrorShutdown:             return "error_shutdown";
        case StoreStatus::ErrorIo:                   return "error_io";
        case StoreStatus::ErrorInternal:             return "error_internal";
    }
    return "unknown";
}

template <typename T>
struct Result {
    T           value{};
    StoreStatus status = StoreStatus::Success;
    std::string error_message;

    bool ok() const { return status == StoreStatus::Success; }
    explicit operator bool() const { return ok(); }

    static Result success(T v) {
        return {std::move(v), StoreStatus::Success, ""};
    }
    static Result error(StoreStatus s, std::string msg) {
        return {T{}, s, std::move(msg)};
    }
};

template <>
struct Result<void> {
    StoreStatus status = StoreStatus::Success;
    std::string error_message;

    bool ok() const { return status == StoreStatus::Success; }
    explicit operator bool() const { return ok(); }

    static Result success() {
        return {StoreStatus::Success, ""};
    }
    static Result error(StoreStatus s, std::string msg) {
        return {s, std::move(msg)};
    }
};

} // namespace simulacrum::rag
