#pragma once

#include "machina/status.hpp"
#include "machina/types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <variant>

namespace simulacrum::machina {

enum class EventKind { Started, PromptReady, TextDelta, ReasoningDelta, AudioChunk, Segment, EmbeddingReady, Metrics, Completed, Cancelled, Error };
inline const char* event_kind_name(EventKind k) noexcept {
    switch (k) {
        case EventKind::Started: return "started";
        case EventKind::PromptReady: return "prompt_ready";
        case EventKind::TextDelta: return "text_delta";
        case EventKind::ReasoningDelta: return "reasoning_delta";
        case EventKind::AudioChunk: return "audio_chunk";
        case EventKind::Segment: return "segment";
        case EventKind::EmbeddingReady: return "embedding_ready";
        case EventKind::Metrics: return "metrics";
        case EventKind::Completed: return "completed";
        case EventKind::Cancelled: return "cancelled";
        case EventKind::Error: return "error";
    }
    return "unknown";
}
struct StartedData { std::string_view backend_name; };
struct PromptReadyData { size_t prompt_tokens = 0, reused_tokens = 0; };
struct TextDeltaData { std::string_view text; int32_t token_id = -1; };
struct ReasoningDeltaData { std::string_view text; };
struct AudioChunkData { const float* samples = nullptr; size_t count = 0; int32_t sample_rate = 0; };
struct SegmentData { double start_sec = 0.0, end_sec = 0.0; std::string_view text; };
struct EmbeddingData { const float* values = nullptr; size_t dimension = 0; const EmbeddingIdentity* identity = nullptr; };
struct CompletedData { FinishReason finish_reason = FinishReason::Unknown; std::string_view matched_stop; };
struct ErrorData { OperationStatus status = OperationStatus::ErrorInternal; std::string_view message; };
using EventPayload = std::variant<std::monostate, StartedData, PromptReadyData, TextDeltaData,
    ReasoningDeltaData, AudioChunkData, SegmentData, EmbeddingData, GenerateMetrics, CompletedData, ErrorData>;
struct GenerateEvent {
    EventKind kind = EventKind::Started;
    Modality modality = Modality::Auto;
    uint64_t request_id = 0;
    size_t batch_index = 0;
    EventPayload payload;
};
using EventCallback = std::function<void(const GenerateEvent&)>;
using SubscriptionId = uint64_t;

} // namespace simulacrum::machina
