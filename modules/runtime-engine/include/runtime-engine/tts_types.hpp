// modules/runtime-engine/include/runtime-engine/tts_types.hpp
#pragma once

#include "runtime-engine/runtime_status.hpp"
#include "runtime-engine/stt_types.hpp" // AudioBuffer

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::engine {

struct TtsConfig {
    std::string backend = "auto"; // "auto" -> sesuai engine.default_backends.tts
    bool        pin_in_memory = false;

    struct Model {
        std::string type = "vits"; // "vits" (Piper) | "kokoro" | "matcha"
        std::string model_path;
        std::string tokens_path;
        std::string lexicon_path;
        std::string data_dir;
        std::string voices_path;
        std::string vocoder_path;
        int32_t     n_threads = 2;
        std::string provider = "cpu";
    } model;

    struct Synthesis {
        int32_t default_speaker_id = 0;
        float   default_speed = 1.0f;
        float   noise_scale = 0.667f;
        float   noise_scale_w = 0.8f;
        float   length_scale = 1.0f;
    } synthesis;
};

struct TtsRequest {
    std::string            text;
    std::optional<int32_t> speaker_id;
    std::optional<float>   speed;

    // Streaming audio per kalimat/segmen (PCM float mono + sample_rate).
    std::function<void(const float* samples, size_t count, int32_t sample_rate)> on_audio_chunk;
    std::shared_ptr<std::atomic<bool>> abort_signal = nullptr;

    bool valid() const { return !text.empty(); }
};

struct TtsResult {
    AudioBuffer audio;
    double      elapsed_ms = 0.0;
    double      rtf = 0.0; // < 1.0 berarti lebih cepat dari real-time
    bool        cancelled = false;
    bool        success = false;
};

class TtsHandle {
public:
    TtsHandle(std::future<Result<TtsResult>> future,
              std::shared_ptr<std::atomic<bool>> abort_signal)
        : future_(std::move(future)), abort_signal_(std::move(abort_signal)) {}

    bool is_done() const {
        return !future_.valid() ||
               future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    void cancel() {
        if (abort_signal_) abort_signal_->store(true, std::memory_order_relaxed);
    }
    Result<TtsResult> get() {
        if (!future_.valid()) {
            return Result<TtsResult>::error(OperationStatus::ErrorInternal, "TtsHandle tidak valid");
        }
        return future_.get();
    }

private:
    mutable std::future<Result<TtsResult>> future_;
    std::shared_ptr<std::atomic<bool>> abort_signal_;
};

TtsConfig load_tts_config(const std::string& path);

} // namespace simulacrum::engine
