// modules/runtime-engine/src/backends/sherpa_onnx/sherpa_tts_backend.hpp
#pragma once

#include "core/backend_interface.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct SherpaOnnxOfflineTts;

namespace simulacrum::engine {

class SherpaTtsBackend final : public ITtsBackend {
public:
    SherpaTtsBackend() = default;
    ~SherpaTtsBackend() override { shutdown(); }

    Result<TtsResult> synthesize(
        const std::string& config_path,
        const TtsRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        const std::atomic<bool>* runtime_abort) override;

    Result<TtsResult> synthesize(
        const TtsConfig& config,
        const TtsRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        const std::atomic<bool>* runtime_abort) override;

    void preload(const std::string& config_path, const EngineConfig& engine_cfg) override;

    std::vector<ResidentModelInfo> resident_models() const;
    void evict_idle_model(const std::string& model_key);
    void shutdown();

private:
    struct TtsSession {
        std::mutex mutex; // Lock per sesi
        std::atomic<int32_t> active_users{0};
        std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();

        std::string session_key;
        std::string config_path;
        uint64_t    config_fingerprint = 0;
        std::string model_key;
        TtsConfig   config;
        int32_t     sample_rate = 22050;

        const SherpaOnnxOfflineTts* tts = nullptr;
        OperationStatus load_status = OperationStatus::ErrorModelLoadFailed;
        std::string     load_error;

        ~TtsSession();
        bool valid() const { return tts != nullptr; }
        bool is_in_use() const { return active_users.load(std::memory_order_acquire) > 0; }
    };

    std::shared_ptr<TtsSession> get_or_create_from_file(const std::string& config_path);
    std::shared_ptr<TtsSession> get_or_create_from_struct(const TtsConfig& config);
    static void load_tts(const TtsConfig& cfg, TtsSession& session);
    static Result<TtsResult> run_synthesize(
        TtsSession& session,
        const TtsRequest& request,
        bool stream,
        const std::atomic<bool>* runtime_abort);

    mutable std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<TtsSession>> sessions_;
};

} // namespace simulacrum::engine
