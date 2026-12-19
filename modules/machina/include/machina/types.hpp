#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::machina {

enum class Modality { Auto, Llm, Embedding, Stt, Tts };
inline const char* modality_name(Modality m) noexcept {
    switch (m) {
        case Modality::Auto: return "auto";
        case Modality::Llm: return "llm";
        case Modality::Embedding: return "embedding";
        case Modality::Stt: return "stt";
        case Modality::Tts: return "tts";
    }
    return "unknown";
}
inline Modality parse_modality(const std::string& s) noexcept {
    if (s == "llm") return Modality::Llm;
    if (s == "embedding") return Modality::Embedding;
    if (s == "stt") return Modality::Stt;
    if (s == "tts") return Modality::Tts;
    return Modality::Auto;
}

struct AudioBuffer {
    std::vector<float> samples;
    int32_t sample_rate = 16000;
    bool empty() const noexcept { return samples.empty() || sample_rate <= 0; }
    double duration_sec() const noexcept {
        return sample_rate > 0 ? static_cast<double>(samples.size()) / static_cast<double>(sample_rate) : 0.0;
    }
};

enum class EmbeddingPooling { Unspecified = -1, None = 0, Mean = 1, Cls = 2, Last = 3, Rank = 4 };
inline const char* pooling_name(EmbeddingPooling p) noexcept {
    switch (p) {
        case EmbeddingPooling::None: return "none";
        case EmbeddingPooling::Mean: return "mean";
        case EmbeddingPooling::Cls: return "cls";
        case EmbeddingPooling::Last: return "last";
        case EmbeddingPooling::Rank: return "rank";
        default: return "unspecified";
    }
}
struct EmbeddingIdentity {
    std::string model_id;
    std::string model_version;
    int32_t dimension = 0;
    EmbeddingPooling pooling = EmbeddingPooling::Unspecified;
    bool normalize = false;
    std::string preprocessing_version;
    bool compatible_with(const EmbeddingIdentity& other) const {
        return model_id == other.model_id && model_version == other.model_version &&
            dimension == other.dimension && pooling == other.pooling && normalize == other.normalize &&
            preprocessing_version == other.preprocessing_version;
    }
    std::string to_string() const {
        return model_id + "@" + model_version + " (dim=" + std::to_string(dimension) +
            ", pool=" + pooling_name(pooling) + ", norm=" + (normalize ? "true" : "false") +
            ", preprocessing=" + preprocessing_version + ")";
    }
};
struct ChatToolCall { std::string name; std::string arguments; std::string id; };
struct ChatMessage {
    std::string role, content, reasoning_content, tool_name, tool_call_id;
    std::vector<ChatToolCall> tool_calls;
};
struct ChatTool { std::string name, description; std::string parameters = "{}"; };
struct SttSegment { double start_sec = 0.0, end_sec = 0.0; std::string text; };
struct GenerateMetrics {
    double total_time_ms = 0.0;
    int32_t prompt_tokens = 0;
    double prompt_time_ms = 0.0, prefill_tps = 0.0;
    int32_t gen_tokens = 0;
    double gen_time_ms = 0.0, generation_tps = 0.0, ttft_ms = 0.0;
    bool cache_hit = false;
    size_t reused_tokens = 0;
    double reuse_time_ms = 0.0, reuse_tps = 0.0;
    size_t context_size = 0;
    double context_usage_percent = 0.0;
    double audio_duration_sec = 0.0, rtf = 0.0;
};

} // namespace simulacrum::machina
