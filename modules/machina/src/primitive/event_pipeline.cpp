#include "primitive/event_pipeline.hpp"
#include "primitive/stream_buffer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <sstream>
#include <utility>

namespace simulacrum::machina {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::string_view kThinkOpen = "<think>";
constexpr std::string_view kThinkClose = "</think>";

void l2_normalize(std::vector<float>& values) {
    double sum = 0.0;
    for (float value : values) sum += static_cast<double>(value) * value;
    const double norm = std::sqrt(sum);
    if (norm > 1e-10) for (float& value : values) value = static_cast<float>(value / norm);
}
bool sampler_params_valid(const SamplerParams& s) noexcept {
    if (!std::isfinite(s.temperature) || !std::isfinite(s.top_p) || !std::isfinite(s.min_p) ||
        !std::isfinite(s.penalty_repeat) || !std::isfinite(s.penalty_freq) || !std::isfinite(s.penalty_present) ||
        !std::isfinite(s.mirostat_tau) || !std::isfinite(s.mirostat_eta) || !std::isfinite(s.dry_multiplier) ||
        !std::isfinite(s.dry_base) || !std::isfinite(s.banned_token_bias) || s.banned_token_bias >= 0.0f) return false;
    if (s.mode != "standard" && s.mode != "greedy" && s.mode != "mirostat_v2" && s.mode != "dry") return false;
    if ((s.mode == "standard" || s.mode == "dry") &&
        (s.top_k < 1 || s.top_p <= 0.0f || s.top_p > 1.0f || s.min_p < 0.0f || s.min_p > 1.0f)) return false;
    if (s.mode == "standard" && (s.temperature <= 0.0f || s.penalty_last_n < 0 ||
        s.penalty_repeat <= 0.0f || s.penalty_freq < 0.0f || s.penalty_present < 0.0f)) return false;
    if (s.mode == "mirostat_v2" && (s.mirostat_tau <= 0.0f || s.mirostat_eta <= 0.0f)) return false;
    return s.mode != "dry" || (s.dry_multiplier >= 0.0f && s.dry_base > 0.0f &&
        s.dry_allowed_length >= 0 && s.dry_penalty_last_n >= 0);
}

class ModalityEventSink final : public IEventSink {
public:
    ModalityEventSink(const PreparedRequest& prepared, ModelEntry& entry,
                      EventDispatcher dispatcher, GenerateResult& result)
        : prepared_(prepared), entry_(entry), dispatcher_(std::move(dispatcher)),
          result_(result), start_time_(Clock::now()) {
        result_.modality = prepared_.modality;
        switch (prepared_.modality) {
            case Modality::Llm:
                result_.output = TextOutput{};
                in_thinking_ = prepared_.start_in_thinking;
                stream_buffer_ = std::make_unique<StreamBuffer>(prepared_.options.stop_strings,
                    [this](std::string_view piece) { dispatch(EventKind::TextDelta, TextDeltaData{piece, -1}); });
                break;
            case Modality::Embedding: result_.output = EmbeddingOutput{}; break;
            case Modality::Stt: result_.output = TranscriptOutput{}; break;
            case Modality::Tts: result_.output = AudioOutput{}; break;
            case Modality::Auto: break;
        }
        const std::string backend = entry_.instance ? entry_.instance->backend_name() : entry_.backend_name;
        dispatch(EventKind::Started, StartedData{backend});
    }
    bool is_aborted() const override { return stopped_ || prepared_.is_aborted(); }
    void set_in_thinking(bool in_thinking) override {
        in_thinking_ = in_thinking;
        if (in_thinking && !prepared_.options.strip_thinking) emit_content(kThinkOpen);
    }
    bool emit(const GenerateEvent& event) override {
        if (stopped_) return false;
        if (prepared_.is_aborted()) { result_.finish_reason = FinishReason::Cancelled; stopped_ = true; return false; }
        switch (event.kind) {
            case EventKind::PromptReady: return prompt_ready(event);
            case EventKind::TextDelta: return text_delta(event);
            case EventKind::ReasoningDelta: return reasoning_delta(event);
            case EventKind::AudioChunk: return audio_chunk(event);
            case EventKind::Segment: return segment(event);
            case EventKind::EmbeddingReady: return embedding_ready(event);
            case EventKind::Metrics:
                if (const auto* metrics = std::get_if<GenerateMetrics>(&event.payload)) merge_metrics(*metrics);
                return true;
            case EventKind::Completed:
                if (const auto* completed = std::get_if<CompletedData>(&event.payload)) {
                    if (result_.finish_reason == FinishReason::Unknown) result_.finish_reason = completed->finish_reason;
                    if (auto* text = std::get_if<TextOutput>(&result_.output); text && !completed->matched_stop.empty())
                        text->matched_stop.assign(completed->matched_stop.data(), completed->matched_stop.size());
                }
                return true;
            case EventKind::Cancelled: result_.finish_reason = FinishReason::Cancelled; stopped_ = true; return false;
            case EventKind::Error:
                if (const auto* error = std::get_if<ErrorData>(&event.payload)) {
                    error_status_ = error->status;
                    error_message_.assign(error->message.data(), error->message.size());
                }
                stopped_ = true; return false;
            case EventKind::Started: return true;
        }
        return true;
    }
    void finalize(OperationStatus status, const std::string& error) {
        if (finalized_) return;
        finalized_ = true;
        if (error_status_ != OperationStatus::Success) status = error_status_;
        const std::string final_error = error_message_.empty() ? error : error_message_;
        if (prepared_.modality == Modality::Llm && status == OperationStatus::Success) finish_llm();
        const auto now = Clock::now();
        result_.metrics.total_time_ms = std::chrono::duration<double, std::milli>(now - start_time_).count();
        if (prepared_.modality == Modality::Llm) {
            result_.metrics.gen_tokens = gen_tokens_;
            if (first_token_recorded_) {
                result_.metrics.ttft_ms = std::chrono::duration<double, std::milli>(first_token_time_ - start_time_).count();
                result_.metrics.gen_time_ms = std::chrono::duration<double, std::milli>(now - first_token_time_).count();
                if (result_.metrics.gen_time_ms > 0.0) result_.metrics.generation_tps = gen_tokens_ * 1000.0 / result_.metrics.gen_time_ms;
            }
            if (result_.metrics.context_size == 0 && entry_.instance) result_.metrics.context_size = entry_.instance->context_size();
        } else if (prepared_.modality == Modality::Tts) {
            if (auto* output = std::get_if<AudioOutput>(&result_.output)) {
                const double duration = output->audio.duration_sec();
                result_.metrics.audio_duration_sec = duration;
                output->rtf = duration > 0.0 ? result_.metrics.total_time_ms / 1000.0 / duration : 0.0;
                result_.metrics.rtf = output->rtf;
            }
        } else if (prepared_.modality == Modality::Stt) {
            if (const auto* output = std::get_if<TranscriptOutput>(&result_.output))
                result_.metrics.audio_duration_sec = output->audio_duration_sec;
        }
        if (status != OperationStatus::Success) {
            result_.success = false;
            result_.error_message = final_error;
            dispatch(EventKind::Error, ErrorData{status, result_.error_message});
            return;
        }
        if (prepared_.is_aborted() && result_.finish_reason == FinishReason::Unknown) result_.finish_reason = FinishReason::Cancelled;
        else if (result_.finish_reason == FinishReason::Unknown) result_.finish_reason = FinishReason::EOG;
        if (prepared_.options.collect_metrics) dispatch(EventKind::Metrics, result_.metrics);
        result_.success = true;
        if (result_.finish_reason == FinishReason::Cancelled) dispatch(EventKind::Cancelled, std::monostate{});
        else {
            std::string_view stop;
            if (const auto* text = std::get_if<TextOutput>(&result_.output)) stop = text->matched_stop;
            dispatch(EventKind::Completed, CompletedData{result_.finish_reason, stop});
        }
    }
    OperationStatus error_status() const noexcept { return error_status_; }
    const std::string& error_message() const noexcept { return error_message_; }
private:
    void dispatch(EventKind kind, EventPayload payload) noexcept {
        GenerateEvent event;
        event.kind = kind; event.modality = prepared_.modality;
        event.request_id = prepared_.request_id; event.batch_index = prepared_.batch_index;
        event.payload = std::move(payload); dispatcher_.dispatch(event);
    }
    bool prompt_ready(const GenerateEvent& event) {
        if (const auto* data = std::get_if<PromptReadyData>(&event.payload)) {
            result_.metrics.prompt_tokens = static_cast<int32_t>(std::min(data->prompt_tokens, static_cast<size_t>(INT32_MAX)));
            result_.metrics.reused_tokens = data->reused_tokens;
            result_.metrics.cache_hit = data->reused_tokens > 0;
            dispatch(EventKind::PromptReady, *data);
        }
        return true;
    }
    bool text_delta(const GenerateEvent& event) {
        const auto* delta = std::get_if<TextDeltaData>(&event.payload);
        if (!delta) return true;
        if (prepared_.modality == Modality::Stt) {
            if (auto* output = std::get_if<TranscriptOutput>(&result_.output)) {
                if (!has_stt_segments_ && !delta->text.empty()) { if (!output->text.empty()) output->text.push_back(' '); output->text.append(delta->text.data(), delta->text.size()); }
            }
            dispatch(EventKind::TextDelta, *delta); return true;
        }
        if (prepared_.modality != Modality::Llm) { dispatch(EventKind::TextDelta, *delta); return true; }
        if (prepared_.options.max_tokens == 0) { result_.finish_reason = FinishReason::Length; stopped_ = true; return false; }
        record_first_token();
        auto* output = std::get_if<TextOutput>(&result_.output);
        if (delta->token_id >= 0) {
            const int32_t max_repeat = prepared_.model_config.llm_params().max_token_repeat_streak;
            if (max_repeat > 0) {
                if (delta->token_id == last_token_id_) {
                    if (++repeat_streak_ >= max_repeat) { result_.finish_reason = FinishReason::EOG; stopped_ = true; return false; }
                } else { last_token_id_ = delta->token_id; repeat_streak_ = 1; }
            }
            if (output) output->generated_tokens.push_back(delta->token_id);
        }
        ++gen_tokens_;
        if (process_llm_piece(delta->text)) { stopped_ = true; return false; }
        if (prepared_.options.max_tokens > 0 && gen_tokens_ >= prepared_.options.max_tokens) {
            result_.finish_reason = FinishReason::Length; stopped_ = true; return false;
        }
        return true;
    }
    void record_first_token() {
        if (!first_token_recorded_) { first_token_time_ = Clock::now(); first_token_recorded_ = true; }
    }
    bool reasoning_delta(const GenerateEvent& event) {
        const auto* delta = std::get_if<ReasoningDeltaData>(&event.payload);
        if (!delta) return true;
        if (prepared_.modality == Modality::Llm && prepared_.options.max_tokens == 0) { result_.finish_reason = FinishReason::Length; stopped_ = true; return false; }
        record_first_token();
        if (auto* output = std::get_if<TextOutput>(&result_.output)) output->reasoning.append(delta->text.data(), delta->text.size());
        dispatch(EventKind::ReasoningDelta, *delta);
        if (prepared_.modality == Modality::Llm) {
            ++gen_tokens_;
            if (!prepared_.options.strip_thinking && emit_content(delta->text)) { stopped_ = true; return false; }
            if (prepared_.options.max_tokens > 0 && gen_tokens_ >= prepared_.options.max_tokens) { result_.finish_reason = FinishReason::Length; stopped_ = true; return false; }
        }
        return true;
    }
    bool audio_chunk(const GenerateEvent& event) {
        const auto* chunk = std::get_if<AudioChunkData>(&event.payload);
        if (!chunk || !chunk->samples || chunk->count == 0) return true;
        if (auto* output = std::get_if<AudioOutput>(&result_.output)) {
            if (chunk->sample_rate > 0) output->audio.sample_rate = chunk->sample_rate;
            output->audio.samples.insert(output->audio.samples.end(), chunk->samples, chunk->samples + chunk->count);
        }
        dispatch(EventKind::AudioChunk, *chunk);
        return !prepared_.is_aborted();
    }
    bool segment(const GenerateEvent& event) {
        const auto* data = std::get_if<SegmentData>(&event.payload);
        if (!data) return true;
        if (auto* output = std::get_if<TranscriptOutput>(&result_.output)) {
            SttSegment item{data->start_sec, data->end_sec, std::string(data->text)};
            has_stt_segments_ = true;
            if (!item.text.empty()) { if (!output->text.empty()) output->text.push_back(' '); output->text += item.text; }
            output->segments.push_back(std::move(item));
            output->audio_duration_sec = std::max(output->audio_duration_sec, data->end_sec);
        }
        dispatch(EventKind::Segment, *data); return true;
    }
    bool embedding_ready(const GenerateEvent& event) {
        const auto* embedding = std::get_if<EmbeddingData>(&event.payload);
        if (!embedding || !embedding->values || embedding->dimension == 0) return true;
        const auto& params = prepared_.model_config.embedding_params();
        if (params.dimensions > 0 && static_cast<size_t>(params.dimensions) != embedding->dimension) {
            error_status_ = OperationStatus::ErrorInvalidConfig;
            error_message_ = "Embedding dimension mismatch: expected " + std::to_string(params.dimensions) + ", got " + std::to_string(embedding->dimension);
            stopped_ = true; return false;
        }
        auto* output = std::get_if<EmbeddingOutput>(&result_.output);
        if (!output) return true;
        output->values.assign(embedding->values, embedding->values + embedding->dimension);
        if (!result_.metrics.cache_hit && params.normalize) l2_normalize(output->values);
        output->dimension = static_cast<int32_t>(embedding->dimension);
        if (embedding->identity) output->identity = *embedding->identity;
        else if (entry_.instance) {
            output->identity.model_id = entry_.instance->model_id();
            output->identity.model_version = entry_.instance->model_version();
            output->identity.dimension = output->dimension;
            output->identity.pooling = entry_.instance->embedding_pooling();
        }
        output->identity.normalize = params.normalize;
        if (const auto* text = std::get_if<TextInput>(&prepared_.input)) {
            output->identity.preprocessing_version = EventPipeline::embedding_preprocessing_fingerprint(*text);
            const size_t capacity = prepared_.env_config.batch_pool.enabled ? prepared_.env_config.batch_pool.embedding_cache_size : 0;
            if (capacity > 0) entry_.cache_put(text->render(), output->values, capacity);
        }
        dispatch(EventKind::EmbeddingReady, EmbeddingData{output->values.data(), output->values.size(), &output->identity});
        return true;
    }
    bool emit_content(std::string_view text) {
        if (text.empty()) return false;
        auto* output = std::get_if<TextOutput>(&result_.output);
        if (!output || !stream_buffer_) return false;
        std::string stop;
        if (stream_buffer_->process_piece(text, output->text, stop)) {
            result_.finish_reason = FinishReason::StopString;
            output->matched_stop = std::move(stop);
            return true;
        }
        return false;
    }
    bool process_llm_piece(std::string_view piece) {
        tag_buffer_.append(piece.data(), piece.size());
        while (!tag_buffer_.empty()) {
            if (!in_thinking_) {
                const size_t pos = tag_buffer_.find(kThinkOpen);
                if (pos != std::string::npos) {
                    if (pos && emit_content(std::string_view(tag_buffer_).substr(0, pos))) return true;
                    in_thinking_ = true;
                    if (!prepared_.options.strip_thinking && emit_content(kThinkOpen)) return true;
                    tag_buffer_.erase(0, pos + kThinkOpen.size()); continue;
                }
                const size_t hold = suffix_prefix(tag_buffer_, kThinkOpen);
                if (tag_buffer_.size() > hold) {
                    const size_t count = tag_buffer_.size() - hold;
                    if (emit_content(std::string_view(tag_buffer_).substr(0, count))) return true;
                    tag_buffer_.erase(0, count);
                }
                break;
            }
            const size_t pos = tag_buffer_.find(kThinkClose);
            if (pos != std::string::npos) {
                if (pos) {
                    const std::string_view reasoning(tag_buffer_.data(), pos);
                    if (auto* output = std::get_if<TextOutput>(&result_.output)) output->reasoning.append(reasoning.data(), reasoning.size());
                    dispatch(EventKind::ReasoningDelta, ReasoningDeltaData{reasoning});
                    if (!prepared_.options.strip_thinking && emit_content(reasoning)) return true;
                }
                in_thinking_ = false;
                if (!prepared_.options.strip_thinking && emit_content(kThinkClose)) return true;
                tag_buffer_.erase(0, pos + kThinkClose.size()); continue;
            }
            const size_t hold = suffix_prefix(tag_buffer_, kThinkClose);
            if (tag_buffer_.size() > hold) {
                const size_t count = tag_buffer_.size() - hold;
                const std::string_view reasoning(tag_buffer_.data(), count);
                if (auto* output = std::get_if<TextOutput>(&result_.output)) output->reasoning.append(reasoning.data(), reasoning.size());
                dispatch(EventKind::ReasoningDelta, ReasoningDeltaData{reasoning});
                if (!prepared_.options.strip_thinking && emit_content(reasoning)) return true;
                tag_buffer_.erase(0, count);
            }
            break;
        }
        return false;
    }
    static size_t suffix_prefix(const std::string& value, std::string_view tag) noexcept {
        const size_t max_len = std::min(value.size(), tag.size() - 1);
        for (size_t len = max_len; len > 0; --len)
            if (value.compare(value.size() - len, len, tag.data(), len) == 0) return len;
        return 0;
    }
    void finish_llm() {
        if (!tag_buffer_.empty() && result_.finish_reason != FinishReason::StopString) {
            if (in_thinking_) {
                const std::string_view text(tag_buffer_);
                if (auto* output = std::get_if<TextOutput>(&result_.output)) output->reasoning.append(text.data(), text.size());
                dispatch(EventKind::ReasoningDelta, ReasoningDeltaData{text});
                if (!prepared_.options.strip_thinking) emit_content(text);
            } else emit_content(tag_buffer_);
            tag_buffer_.clear();
        }
        if (stream_buffer_ && result_.finish_reason != FinishReason::StopString) stream_buffer_->flush_remaining();
        if (prepared_.options.strip_thinking) {
            if (auto* output = std::get_if<TextOutput>(&result_.output)) {
                const size_t open = output->text.find(kThinkOpen);
                const size_t close = output->text.find(kThinkClose, open == std::string::npos ? 0 : open);
                if (open != std::string::npos && close != std::string::npos)
                    output->text.erase(open, close + kThinkClose.size() - open);
            }
        }
    }
    void merge_metrics(const GenerateMetrics& metrics) noexcept {
        if (metrics.prompt_tokens > 0) result_.metrics.prompt_tokens = metrics.prompt_tokens;
        if (metrics.prompt_time_ms > 0.0) result_.metrics.prompt_time_ms = metrics.prompt_time_ms;
        if (metrics.prefill_tps > 0.0) result_.metrics.prefill_tps = metrics.prefill_tps;
        if (metrics.reused_tokens > 0) result_.metrics.reused_tokens = metrics.reused_tokens;
        if (metrics.cache_hit) result_.metrics.cache_hit = true;
        if (metrics.reuse_time_ms > 0.0) result_.metrics.reuse_time_ms = metrics.reuse_time_ms;
        if (metrics.reuse_tps > 0.0) result_.metrics.reuse_tps = metrics.reuse_tps;
        if (metrics.context_size > 0) result_.metrics.context_size = metrics.context_size;
        if (metrics.context_usage_percent > 0.0) result_.metrics.context_usage_percent = metrics.context_usage_percent;
        if (metrics.audio_duration_sec > 0.0) result_.metrics.audio_duration_sec = metrics.audio_duration_sec;
    }
    const PreparedRequest& prepared_;
    ModelEntry& entry_;
    EventDispatcher dispatcher_;
    GenerateResult& result_;
    Clock::time_point start_time_;
    Clock::time_point first_token_time_{};
    bool first_token_recorded_ = false, in_thinking_ = false, stopped_ = false, finalized_ = false;
    bool has_stt_segments_ = false;
    int32_t gen_tokens_ = 0, last_token_id_ = -1, repeat_streak_ = 0;
    std::string tag_buffer_;
    std::unique_ptr<StreamBuffer> stream_buffer_;
    OperationStatus error_status_ = OperationStatus::Success;
    std::string error_message_;
};
} // namespace

void EventDispatcher::dispatch(const GenerateEvent& event) const noexcept {
    if (request_cb_) { try { request_cb_(event); } catch (...) {} }
    if (batch_cb_) { try { batch_cb_(event); } catch (...) {} }
    for (const auto& callback : global_cbs_) if (callback) { try { callback(event); } catch (...) {} }
}

std::string EventPipeline::embedding_preprocessing_fingerprint(const TextInput& input) {
    std::vector<std::string> names;
    names.reserve(input.variables.size());
    for (const auto& item : input.variables) names.push_back(item.first);
    std::sort(names.begin(), names.end());
    uint64_t hash = 14695981039346656037ull;
    const auto add = [&hash](std::string_view value) {
        for (unsigned char c : value) { hash ^= c; hash *= 1099511628211ull; }
        hash ^= 0xffu; hash *= 1099511628211ull;
    };
    add("machina-embedding-preprocess-v1"); add(input.prompt_template); add(input.text);
    for (const auto& name : names) { add(name); add(input.variables.at(name)); }
    std::ostringstream out; out << "machina-embedding-preprocess-v1:" << std::hex << hash;
    return out.str();
}

Result<PreparedRequest> EventPipeline::prepare(uint64_t request_id, size_t batch_index,
    const ModelConfig& model_cfg, const MachinaConfig& env_cfg, const GenerateRequest& req,
    const ModelCapabilities& caps, const std::atomic<bool>* runtime_abort, const std::atomic<bool>* batch_abort) {
    if (!req.valid()) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "GenerateRequest input tidak valid atau kosong");
    PreparedRequest prepared;
    prepared.request_id = request_id; prepared.batch_index = batch_index; prepared.modality = model_cfg.modality;
    prepared.model_config = model_cfg; prepared.env_config = env_cfg; prepared.input = req.input; prepared.options = req.options;
    prepared.request_abort = req.abort_signal ? req.abort_signal.get() : nullptr;
    prepared.runtime_abort = runtime_abort; prepared.batch_abort = batch_abort;
    prepared.session_id = !req.session_id.empty() ? req.session_id : (!model_cfg.session_id.empty() ? model_cfg.session_id :
        (!env_cfg.session.default_session_id.empty() ? env_cfg.session.default_session_id : "default"));
    switch (model_cfg.modality) {
        case Modality::Llm: {
            if (!std::holds_alternative<TextInput>(prepared.input) && !std::holds_alternative<ChatInput>(prepared.input))
                return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "Modalitas LLM membutuhkan TextInput atau ChatInput");
            if (prepared.options.max_tokens < 0) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidConfig, "options.max_tokens harus >= 0");
            const SamplerParams sampler = prepared.resolved_sampler();
            if (!sampler_params_valid(sampler)) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidConfig, "Parameter sampler LLM di luar rentang valid");
            if (!caps.sampler_modes.empty() && std::find(caps.sampler_modes.begin(), caps.sampler_modes.end(), sampler.mode) == caps.sampler_modes.end())
                return Result<PreparedRequest>::error(OperationStatus::ErrorUnsupportedFeature, "Backend tidak mendukung sampler.mode '" + sampler.mode + "'");
            if (!prepared.options.grammar_gbnf.empty() && !caps.grammar_gbnf) return Result<PreparedRequest>::error(OperationStatus::ErrorUnsupportedFeature, "Backend tidak mendukung grammar GBNF");
            if (!prepared.options.banned_tokens.empty() && !caps.banned_tokens) return Result<PreparedRequest>::error(OperationStatus::ErrorUnsupportedFeature, "Backend tidak mendukung banned_tokens");
            if (prepared.options.anchor_turn > 0 && !prepared.options.reset_session) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidConfig, "anchor_turn > 0 memerlukan reset_session=true");
            if (prepared.options.prepare_prefix_only && (prepared.options.anchor_turn == 0 || !prepared.options.reset_session || prepared.options.max_tokens != 0))
                return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidConfig, "prepare_prefix_only membutuhkan anchor_turn > 0, reset_session=true, max_tokens=0");
            if ((!prepared.options.reset_session || prepared.options.anchor_turn > 0) && !caps.kv_sessions)
                return Result<PreparedRequest>::error(OperationStatus::ErrorUnsupportedFeature, "Backend tidak mendukung sesi KV persisten/anchor_turn");
            if (model_cfg.persistent_cache && !caps.state_snapshot) return Result<PreparedRequest>::error(OperationStatus::ErrorUnsupportedFeature, "Backend tidak mendukung persistent_cache snapshot");
            if (model_cfg.persistent_cache && env_cfg.session_cache_path.empty()) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidConfig, "session_cache_path wajib diisi saat persistent_cache aktif");
            const std::string& system = model_cfg.llm_params().system_prompt;
            if (!system.empty()) {
                if (auto* chat = std::get_if<ChatInput>(&prepared.input)) {
                    const auto it = std::find_if(chat->messages.begin(), chat->messages.end(), [](const ChatMessage& m) { return m.role == "system"; });
                    if (it == chat->messages.end()) {
                        ChatMessage system_message;
                        system_message.role = "system";
                        system_message.content = system;
                        chat->messages.insert(chat->messages.begin(), std::move(system_message));
                    }
                    else if (it->content != system) it->content = system + "\n\n" + it->content;
                } else if (auto* text = std::get_if<TextInput>(&prepared.input)) {
                    text->text = system + "\n\n" + text->render(); text->prompt_template.clear(); text->variables.clear();
                }
            }
            break;
        }
        case Modality::Embedding:
            if (!std::holds_alternative<TextInput>(prepared.input)) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "Modalitas Embedding membutuhkan TextInput");
            break;
        case Modality::Stt: {
            const auto* audio = std::get_if<AudioInput>(&prepared.input);
            if (!audio) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "Modalitas STT membutuhkan AudioInput");
            if (audio->audio.empty() && !audio->wav_path.empty()) {
                std::error_code ec;
                if (!std::filesystem::is_regular_file(audio->wav_path, ec)) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "File WAV tidak ditemukan: " + audio->wav_path);
            }
            break;
        }
        case Modality::Tts: {
            if (!std::holds_alternative<TextInput>(prepared.input)) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "Modalitas TTS membutuhkan TextInput");
            const float speed = prepared.options.speed.value_or(model_cfg.tts_params().default_speed);
            if (!std::isfinite(speed) || speed <= 0.0f) return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidInput, "TTS speed harus > 0");
            break;
        }
        case Modality::Auto: return Result<PreparedRequest>::error(OperationStatus::ErrorInvalidConfig, "ModelConfig.modality tidak boleh Auto saat eksekusi");
    }
    return Result<PreparedRequest>::success(std::move(prepared));
}
std::unique_ptr<IEventSink> EventPipeline::make_sink(const PreparedRequest& prepared, ModelEntry& entry,
    EventDispatcher dispatcher, GenerateResult& result) {
    return std::make_unique<ModalityEventSink>(prepared, entry, std::move(dispatcher), result);
}
OperationStatus EventPipeline::finalize_sink(IEventSink& sink, OperationStatus status, const std::string& error) {
    auto* typed = dynamic_cast<ModalityEventSink*>(&sink);
    if (!typed) return status;
    typed->finalize(status, error);
    return typed->error_status() != OperationStatus::Success ? typed->error_status() : status;
}
bool EventPipeline::try_serve_cached_embedding(const PreparedRequest& prepared, ModelEntry& entry,
    EventDispatcher dispatcher, GenerateResult& result, OperationStatus& status, std::string& error) {
    if (prepared.modality != Modality::Embedding || !prepared.env_config.batch_pool.enabled ||
        prepared.env_config.batch_pool.embedding_cache_size == 0) return false;
    const auto* text = std::get_if<TextInput>(&prepared.input);
    if (!text) return false;
    std::vector<float> cached;
    if (!entry.try_cache_get(text->render(), cached)) return false;
    auto sink = make_sink(prepared, entry, std::move(dispatcher), result);
    result.metrics.cache_hit = true;
    EmbeddingIdentity identity;
    if (entry.instance) {
        identity.model_id = entry.instance->model_id();
        identity.model_version = entry.instance->model_version();
        identity.pooling = entry.instance->embedding_pooling();
    }
    identity.dimension = static_cast<int32_t>(cached.size());
    identity.normalize = prepared.model_config.embedding_params().normalize;
    identity.preprocessing_version = embedding_preprocessing_fingerprint(*text);
    GenerateEvent event;
    event.kind = EventKind::EmbeddingReady; event.modality = Modality::Embedding;
    event.request_id = prepared.request_id; event.batch_index = prepared.batch_index;
    event.payload = EmbeddingData{cached.data(), cached.size(), &identity};
    sink->emit(event);
    status = finalize_sink(*sink, OperationStatus::Success, {});
    error = status == OperationStatus::Success ? std::string{} : result.error_message;
    return true;
}
Result<GenerateResult> EventPipeline::execute_single(uint64_t request_id, size_t batch_index,
    ModelEntry& entry, const ModelConfig& model_cfg, const MachinaConfig& env_cfg,
    const GenerateRequest& request, EventDispatcher dispatcher,
    const std::atomic<bool>* runtime_abort, const std::atomic<bool>* batch_abort) {
    if (!entry.instance) return Result<GenerateResult>::error(OperationStatus::ErrorNotReady, "Model belum termuat pada ModelPool");
    auto prepared_result = prepare(request_id, batch_index, model_cfg, env_cfg, request,
        entry.instance->capabilities(), runtime_abort, batch_abort);
    if (!prepared_result) return Result<GenerateResult>::error(prepared_result.status, std::move(prepared_result.error_message));
    const PreparedRequest& prepared = prepared_result.value;
    GenerateResult result;
    OperationStatus cache_status = OperationStatus::Success;
    std::string cache_error;
    if (try_serve_cached_embedding(prepared, entry, dispatcher, result, cache_status, cache_error))
        return cache_status == OperationStatus::Success ? Result<GenerateResult>::success(std::move(result))
            : Result<GenerateResult>::error(cache_status, std::move(cache_error));
    auto sink = make_sink(prepared, entry, std::move(dispatcher), result);
    if (prepared.is_aborted()) {
        result.finish_reason = FinishReason::Cancelled;
        finalize_sink(*sink, OperationStatus::Success, {});
        return Result<GenerateResult>::success(std::move(result));
    }
    std::string error;
    OperationStatus status;
    {
        std::lock_guard<std::mutex> lock(entry.exec_mutex);
        status = entry.instance->execute(prepared, *sink, error);
    }
    finalize_sink(*sink, status, error);
    const auto* typed = dynamic_cast<const ModalityEventSink*>(sink.get());
    const OperationStatus final_status = typed && typed->error_status() != OperationStatus::Success ? typed->error_status() : status;
    if (final_status != OperationStatus::Success) {
        const std::string final_error = typed && !typed->error_message().empty() ? typed->error_message() : error;
        return Result<GenerateResult>::error(final_status, final_error);
    }
    return Result<GenerateResult>::success(std::move(result));
}

} // namespace simulacrum::machina
