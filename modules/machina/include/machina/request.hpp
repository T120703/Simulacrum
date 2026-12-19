#pragma once

#include "machina/async_handle.hpp"
#include "machina/config.hpp"
#include "machina/event.hpp"
#include "machina/options.hpp"
#include "machina/status.hpp"
#include "machina/types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace simulacrum::machina {

struct TextInput {
    std::string text, prompt_template;
    std::unordered_map<std::string, std::string> variables;
    std::string render() const {
        if (prompt_template.empty()) return text;
        std::string result;
        result.reserve(prompt_template.size() + text.size());
        size_t i = 0;
        while (i < prompt_template.size()) {
            if (prompt_template[i] == '{') {
                const size_t close = prompt_template.find('}', i + 1);
                if (close != std::string::npos) {
                    const std::string key = prompt_template.substr(i + 1, close - i - 1);
                    if (key == "text") { result += text; i = close + 1; continue; }
                    const auto it = variables.find(key);
                    if (it != variables.end()) { result += it->second; i = close + 1; continue; }
                }
            }
            result.push_back(prompt_template[i++]);
        }
        return result;
    }
    bool valid() const noexcept { return !text.empty(); }
};
struct ChatInput {
    std::vector<ChatMessage> messages;
    std::vector<ChatTool> tools;
    std::string tool_choice = "auto";
    bool parallel_tool_calls = false;
    std::map<std::string, std::string> chat_template_kwargs;
    std::string continue_final_message = "none";
    bool force_pure_content = false;
    bool valid() const noexcept { return !messages.empty(); }
};
struct AudioInput {
    AudioBuffer audio;
    std::string wav_path;
    bool valid() const noexcept { return !audio.empty() || !wav_path.empty(); }
};
using GenerateInput = std::variant<TextInput, ChatInput, AudioInput>;
struct GenerateOptions {
    int32_t max_tokens = 256;
    std::vector<std::string> stop_strings;
    std::string grammar_gbnf, grammar_root = "root";
    std::vector<std::string> banned_tokens;
    bool strip_thinking = true, reset_session = true;
    uint32_t anchor_turn = 0;
    bool prepare_prefix_only = false;
    std::optional<float> temperature, top_p;
    std::optional<int32_t> top_k;
    std::string language;
    std::optional<int32_t> speaker_id;
    std::optional<float> speed;
    bool collect_metrics = false;
    BackendOptionMap extra;
};
struct GenerateRequest {
    std::string session_id;
    GenerateInput input;
    GenerateOptions options;
    EventCallback on_event;
    std::shared_ptr<std::atomic<bool>> abort_signal;
    bool valid() const noexcept { return std::visit([](const auto& p) { return p.valid(); }, input); }
};
struct TextOutput { std::string text, reasoning; std::vector<int32_t> generated_tokens; std::string matched_stop; };
struct EmbeddingOutput { std::vector<float> values; int32_t dimension = 0; EmbeddingIdentity identity; };
struct TranscriptOutput { std::string text, detected_language; std::vector<SttSegment> segments; double audio_duration_sec = 0.0; };
struct AudioOutput { AudioBuffer audio; double rtf = 0.0; };
using GenerateOutput = std::variant<std::monostate, TextOutput, EmbeddingOutput, TranscriptOutput, AudioOutput>;
struct GenerateResult {
    Modality modality = Modality::Auto;
    FinishReason finish_reason = FinishReason::Unknown;
    GenerateOutput output;
    GenerateMetrics metrics;
    bool success = false;
    std::string error_message;
    const TextOutput* as_text() const noexcept { return std::get_if<TextOutput>(&output); }
    const EmbeddingOutput* as_embedding() const noexcept { return std::get_if<EmbeddingOutput>(&output); }
    const TranscriptOutput* as_transcript() const noexcept { return std::get_if<TranscriptOutput>(&output); }
    const AudioOutput* as_audio() const noexcept { return std::get_if<AudioOutput>(&output); }
};
struct BatchGenerateItem { ConfigSource<ModelConfig> config; GenerateRequest request; };
struct BatchGenerateRequest {
    std::vector<BatchGenerateItem> items;
    bool auto_multi_sequence = true;
    uint32_t default_max_seq_per_context = 4;
    size_t max_parallel_groups = 0;
    bool fail_fast = false;
    EventCallback on_event;
    bool valid() const noexcept { return !items.empty(); }
};
struct BatchGenerateResult {
    struct Item {
        size_t input_index = 0;
        OperationStatus status = OperationStatus::Success;
        GenerateResult result;
        std::string error_message;
        bool ok() const noexcept { return status == OperationStatus::Success; }
    };
    std::vector<Item> items;
    size_t execution_groups_count = 0, multi_seq_groups_count = 0;
    double total_elapsed_ms = 0.0;
    size_t successful_count() const noexcept {
        size_t n = 0;
        for (const auto& item : items) if (item.ok()) ++n;
        return n;
    }
    size_t failed_count() const noexcept { return items.size() - successful_count(); }
    bool valid() const noexcept { return !items.empty(); }
};
using GenerateHandle = AsyncHandle<GenerateResult>;
using BatchGenerateHandle = AsyncHandle<BatchGenerateResult>;

} // namespace simulacrum::machina
