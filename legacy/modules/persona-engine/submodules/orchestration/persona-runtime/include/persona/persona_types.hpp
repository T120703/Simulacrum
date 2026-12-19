#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::persona {

enum class PersonaStatus : uint8_t {
    Success = 0,
    ErrorNotOpen,
    ErrorInvalidConfig,
    ErrorDatabaseIo,
    ErrorInternal
};

inline const char* persona_status_name(PersonaStatus s) {
    switch (s) {
        case PersonaStatus::Success:            return "Success";
        case PersonaStatus::ErrorNotOpen:       return "ErrorNotOpen";
        case PersonaStatus::ErrorInvalidConfig: return "ErrorInvalidConfig";
        case PersonaStatus::ErrorDatabaseIo:    return "ErrorDatabaseIo";
        case PersonaStatus::ErrorInternal:      return "ErrorInternal";
    }
    return "ErrorInternal";
}

template <typename T>
struct PersonaResult {
    PersonaStatus status = PersonaStatus::Success;
    T             value{};
    std::string   error_message;

    bool ok() const noexcept { return status == PersonaStatus::Success; }

    static PersonaResult<T> success(T val) {
        PersonaResult<T> r;
        r.status = PersonaStatus::Success;
        r.value  = std::move(val);
        return r;
    }

    static PersonaResult<T> fail(PersonaStatus st, std::string msg) {
        PersonaResult<T> r;
        r.status        = st;
        r.error_message = std::move(msg);
        return r;
    }
};

// Callback log netral (tidak mengikat ke logger spesifik aplikasi)
using PersonaLogSink = std::function<void(
    const std::string& tag,
    const std::string& summary,
    const std::string& detail_block)>;

// Pesan generik untuk stimulus prompt tunggal maupun jendela riwayat percakapan
struct PromptMessage {
    std::string role;          // "user" | "assistant" | "system" | "tool" | custom
    std::string content;
    int64_t     timestamp_ms = 0;
};

enum class StimulusKind : uint8_t {
    Prompt,       // 1 pesan tunggal ATAU riwayat chat [msg_0..msg_k]
    SystemEvent   // event situasional ("startup_greeting", "idle_gap", "task_done", dll.)
};

struct PersonaConfig {
    std::string    db_path;
    std::string    proto_cache_path;
    std::string    emotion_model_id            = "plutchik";
    int64_t        idle_decay_sec              = 1800;
    int64_t        quick_reply_max_sec         = 10;
    size_t         default_history_window      = 6;
    float          evolved_prune_min_weight    = 0.15f;
    float          closed_loop_reward_baseline = 0.65f;
    nlohmann::json extra                       = nlohmann::json::object();
};

} // namespace simulacrum::persona