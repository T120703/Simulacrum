// modules/runtime-engine/src/backends/sherpa_onnx/sherpa_stt_backend.hpp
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

struct SherpaOnnxOfflineRecognizer;

namespace simulacrum::engine {

class SherpaSttBackend final : public ISttBackend {
public:
    SherpaSttBackend() = default;
    ~SherpaSttBackend() override { shutdown(); }

    Result<SttResult> transcribe(
        const std::string& config_path,
        const SttRequest& request,
        const EngineConfig& engine_cfg,
        const std::atomic<bool>* runtime_abort) override;

    Result<SttResult> transcribe(
        const SttConfig& config,
        const SttRequest& request,
        const EngineConfig& engine_cfg,
        const std::atomic<bool>* runtime_abort) override;

    void preload(const std::string& config_path, const EngineConfig& engine_cfg) override;

    std::vector<ResidentModelInfo> resident_models() const;
    void evict_idle_model(const std::string& model_key);
    void shutdown();

private:
    struct SttSession {
        std::mutex mutex; // Lock per sesi
        std::atomic<int32_t> active_users{0};
        std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();

        std::string session_key;
        std::string config_path;
        uint64_t config_fingerprint = 0;
        std::string model_key;
        SttConfig config;

        const SherpaOnnxOfflineRecognizer* recognizer = nullptr;
        OperationStatus load_status = OperationStatus::ErrorModelLoadFailed;
        std::string load_error;

        ~SttSession();
        bool valid() const { return recognizer != nullptr; }
        bool is_in_use() const { return active_users.load(std::memory_order_acquire) > 0; }
    };

    std::shared_ptr<SttSession> get_or_create_from_file(const std::string& config_path);
    std::shared_ptr<SttSession> get_or_create_from_struct(const SttConfig& config);
    static void load_recognizer(const SttConfig& cfg, SttSession& session);
    static Result<SttResult> run_transcribe(
        SttSession& session,
        const SttRequest& request,
        const std::atomic<bool>* runtime_abort);

    mutable std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<SttSession>> sessions_;
};

} // namespace simulacrum::engine
