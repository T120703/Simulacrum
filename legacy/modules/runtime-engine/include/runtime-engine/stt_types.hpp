// modules/runtime-engine/include/runtime-engine/stt_types.hpp
#pragma once

#include "runtime-engine/runtime_status.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::engine {

struct AudioBuffer {
    std::vector<float> samples; // PCM mono float32, rentang [-1.0, 1.0]
    int32_t            sample_rate = 16000;

    bool empty() const { return samples.empty() || sample_rate <= 0; }
    double duration_sec() const {
        return sample_rate > 0 ? static_cast<double>(samples.size()) / sample_rate : 0.0;
    }
};

struct SttConfig {
    std::string backend = "auto"; // "auto" -> sesuai engine.default_backends.stt
    bool        pin_in_memory = false;

    struct Model {
        std::string type = "whisper"; // "whisper" | "transducer" | "paraformer" | "sense_voice"
        std::string model_dir;
        std::string encoder_path;
        std::string decoder_path;
        std::string joiner_path;
        std::string tokens_path;
        std::string vad_model_path;
        std::string language = "auto";
        std::string task = "transcribe";
        int32_t     n_threads = 4;
        std::string provider = "cpu";
    } model;

    struct Decoding {
        std::string method = "greedy_search";
        int32_t     max_active_paths = 4;
        bool        enable_vad = false;
        float       vad_threshold = 0.5f;
    } decoding;
};

struct SttRequest {
    AudioBuffer audio;
    std::string wav_path;
    std::string language_override;
    std::function<void(const std::string& partial_text)> on_partial;
    std::shared_ptr<std::atomic<bool>> abort_signal = nullptr;

    bool valid() const { return !audio.empty() || !wav_path.empty(); }
};

struct SttSegment {
    double      start_sec = 0.0;
    double      end_sec = 0.0;
    std::string text;
};

struct SttResult {
    std::string             text;
    std::string             detected_language;
    std::vector<SttSegment> segments;
    double                  audio_duration_sec = 0.0;
    double                  elapsed_ms = 0.0;
    bool                    cancelled = false;
    bool                    success = false;
};

class SttHandle {
public:
    SttHandle(std::future<Result<SttResult>> future,
              std::shared_ptr<std::atomic<bool>> abort_signal)
        : future_(std::move(future)), abort_signal_(std::move(abort_signal)) {}

    bool is_done() const {
        return !future_.valid() ||
               future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    void cancel() {
        if (abort_signal_) abort_signal_->store(true, std::memory_order_relaxed);
    }
    Result<SttResult> get() {
        if (!future_.valid()) {
            return Result<SttResult>::error(OperationStatus::ErrorInternal, "SttHandle tidak valid");
        }
        return future_.get();
    }

private:
    mutable std::future<Result<SttResult>> future_;
    std::shared_ptr<std::atomic<bool>> abort_signal_;
};

SttConfig load_stt_config(const std::string& path);

} // namespace simulacrum::engine
