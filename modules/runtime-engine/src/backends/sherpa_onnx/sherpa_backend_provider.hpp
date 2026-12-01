// modules/runtime-engine/src/backends/sherpa_onnx/sherpa_backend_provider.hpp
#pragma once

#include "core/backend_interface.hpp"
#include "backends/sherpa_onnx/sherpa_stt_backend.hpp"
#include "backends/sherpa_onnx/sherpa_tts_backend.hpp"

#include <mutex>
#include <string>
#include <vector>

namespace simulacrum::engine {

class SherpaBackendProvider final : public IBackendProvider {
public:
    SherpaBackendProvider() = default;
    ~SherpaBackendProvider() override { shutdown(); }

    std::string name() const override { return "sherpa_onnx"; }

    BackendCapabilities capabilities() const override {
        return BackendCapabilities{/*llm=*/false, /*embedding=*/false,
                                   /*stt=*/true, /*tts=*/true};
    }

    OperationStatus initialize(const EngineConfig&, std::string&) override {
        std::lock_guard<std::mutex> lock(init_mutex_);
        initialized_ = true;
        return OperationStatus::Success;
    }

    void update_config(const EngineConfig&) override {}

    void shutdown() override {
        std::lock_guard<std::mutex> lock(init_mutex_);
        if (!initialized_) return;
        stt_.shutdown();
        tts_.shutdown();
        initialized_ = false;
    }

    std::vector<ResidentModelInfo> resident_models() const override {
        auto out = stt_.resident_models();
        auto tts = tts_.resident_models();
        out.insert(out.end(), tts.begin(), tts.end());
        return out;
    }

    void evict_idle_model(const std::string& model_key) override {
        stt_.evict_idle_model(model_key);
        tts_.evict_idle_model(model_key);
    }

    ISttBackend* stt() override { return &stt_; }
    ITtsBackend* tts() override { return &tts_; }

private:
    std::mutex init_mutex_;
    bool initialized_ = false;
    SherpaSttBackend stt_;
    SherpaTtsBackend tts_;
};

} // namespace simulacrum::engine
