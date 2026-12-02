#include "generation/generation_pipeline.hpp"
#include "generation/stream_buffer.hpp"
#include "cache/prompt_cache_manager.hpp"
#include "model/tokenizer.hpp"
#include "utils/file_utils.hpp"

#include "llama.h"
#include "chat.h"

#include <chrono>
#include <cmath>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace simulacrum::engine {

namespace {

const std::string kThinkOpen  = std::string("<") + "think>";
const std::string kThinkClose = std::string("</") + "think>";

SamplerConfig resolve_sampler(const LlmConfig::Sampler& s, const GenerationRequest& req) {
    SamplerConfig cfg;
    cfg.mode = s.mode;
    cfg.temperature = req.temperature_override.value_or(s.temperature);
    cfg.top_p = req.top_p_override.value_or(s.top_p);
    cfg.min_p = s.min_p;
    cfg.top_k = req.top_k_override.value_or(s.top_k);
    cfg.penalty_last_n = s.penalty_last_n;
    cfg.penalty_repeat = s.penalty_repeat;
    cfg.penalty_freq = s.penalty_freq;
    cfg.penalty_present = s.penalty_present;
    cfg.seed = s.seed;
    cfg.mirostat_tau = s.mirostat_tau;
    cfg.mirostat_eta = s.mirostat_eta;
    cfg.dry_multiplier = s.dry_multiplier;
    cfg.dry_base = s.dry_base;
    cfg.dry_allowed_length = s.dry_allowed_length;
    cfg.dry_penalty_last_n = s.dry_penalty_last_n;
    cfg.banned_token_bias = s.banned_token_bias;
    return cfg;
}

} // anonymous namespace

std::string GenerationPipeline::apply_chat_template(
    const GenerationSession& session,
    const std::vector<GenerationRequest::ChatMessage>& messages,
    const GenerationRequest& request,
    bool add_assistant) {
    return apply_chat_template(session.model, session.config, messages, request, add_assistant);
}

std::string GenerationPipeline::apply_chat_template(
    const std::shared_ptr<Model>& model,
    const LlmConfig& config,
    const std::vector<GenerationRequest::ChatMessage>& messages,
    const GenerationRequest& request,
    bool add_assistant) {

    std::string template_override = config.chat_template;
    if (template_override == "model" || template_override == "auto") template_override.clear();
    auto templates = common_chat_templates_init(model->raw(), template_override);
    common_chat_templates_inputs inputs;
    inputs.add_generation_prompt = add_assistant;
    inputs.enable_thinking = config.thinking_mode != "disabled";
    inputs.reasoning_format = common_reasoning_format_from_name(config.reasoning_format);
    inputs.parallel_tool_calls = request.parallel_tool_calls;
    inputs.force_pure_content = request.force_pure_content;
    inputs.chat_template_kwargs = request.chat_template_kwargs;

    if (request.tool_choice == "auto") inputs.tool_choice = COMMON_CHAT_TOOL_CHOICE_AUTO;
    else if (request.tool_choice == "required") inputs.tool_choice = COMMON_CHAT_TOOL_CHOICE_REQUIRED;
    else if (request.tool_choice == "none") inputs.tool_choice = COMMON_CHAT_TOOL_CHOICE_NONE;
    else throw std::runtime_error("tool_choice must be 'auto', 'required', or 'none'");

    if (request.continue_final_message == "none") {
        inputs.continue_final_message = COMMON_CHAT_CONTINUATION_NONE;
    } else if (request.continue_final_message == "auto") {
        inputs.continue_final_message = COMMON_CHAT_CONTINUATION_AUTO;
    } else if (request.continue_final_message == "reasoning") {
        inputs.continue_final_message = COMMON_CHAT_CONTINUATION_REASONING;
    } else if (request.continue_final_message == "content") {
        inputs.continue_final_message = COMMON_CHAT_CONTINUATION_CONTENT;
    } else {
        throw std::runtime_error("continue_final_message must be none, auto, reasoning, or content");
    }

    inputs.messages.reserve(messages.size());
    for (const auto& message : messages) {
        common_chat_msg formatted;
        formatted.role = message.role;
        formatted.content = message.content;
        formatted.reasoning_content = message.reasoning_content;
        formatted.tool_name = message.tool_name;
        formatted.tool_call_id = message.tool_call_id;
        for (const auto& call : message.tool_calls) {
            formatted.tool_calls.push_back({call.name, call.arguments, call.id});
        }
        inputs.messages.push_back(std::move(formatted));
    }
    inputs.tools.reserve(request.tools.size());
    for (const auto& tool : request.tools) {
        inputs.tools.push_back({tool.name, tool.description, tool.parameters});
    }

    const auto formatted = common_chat_templates_apply(templates.get(), inputs);
    return formatted.prompt.str();
}

Result<GenerationResult> GenerationPipeline::execute(
    GenerationSession& session,
    const std::string& config_path,
    const GenerationRequest& request,
    const EngineConfig& engine_cfg,
    bool stream,
    bool collect_metrics,
    const std::atomic<bool>* runtime_abort) {

    // 0. Validasi awal sesi dan konteks eksekusi
    if (!session.valid() || !session.context || !session.model) {
        return Result<GenerationResult>::error(OperationStatus::ErrorNotReady,
            "Sesi atau model belum diinisialisasi dengan benar");
    }

    using Clock = std::chrono::steady_clock;
    const auto total_start = Clock::now();
    GenerationResult result;

    if (request.max_tokens < 0) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
            "max_tokens must be greater than or equal to 0");
    }

    try {
        std::vector<GenerationRequest::ChatMessage> messages = request.messages;
        const auto prompt_stage_start = Clock::now();
        std::string prompt_text = request.prompt;

        if (!messages.empty()) {
            if (!session.config.system_prompt.empty()) {
                auto system = std::find_if(messages.begin(), messages.end(), [](const auto& message) {
                    return message.role == "system";
                });
                if (system == messages.end()) {
                    GenerationRequest::ChatMessage system_message;
                    system_message.role = "system";
                    system_message.content = session.config.system_prompt;
                    messages.insert(messages.begin(), std::move(system_message));
                } else if (system->content != session.config.system_prompt) {
                    system->content = session.config.system_prompt + "\n\n" + system->content;
                }
            }
            prompt_text = apply_chat_template(session, messages, request, true);
        } else if (!session.config.system_prompt.empty()) {
            prompt_text = session.config.system_prompt + "\n\n" + request.prompt;
        }

        auto tokens = Tokenizer(session.model).tokenize(prompt_text, false, true);
        if (tokens.empty()) return Result<GenerationResult>::error(OperationStatus::ErrorInternal, "Tokenisasi 0 token");
        if (request.on_prompt_ready) request.on_prompt_ready(tokens.size());

        Tokenizer tok(session.model);
        std::vector<llama_token> banned_token_ids;
        for (const auto& banned : request.banned_tokens) {
            if (banned.empty()) {
                return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                    "banned_tokens entries must not be empty");
            }
            const auto ids = tok.tokenize(banned, false, true);
            if (ids.empty()) {
                return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                    "unable to tokenize a banned_tokens entry");
            }
            for (const auto id : ids) banned_token_ids.push_back(static_cast<llama_token>(id));
        }
        std::sort(banned_token_ids.begin(), banned_token_ids.end());
        banned_token_ids.erase(std::unique(banned_token_ids.begin(), banned_token_ids.end()), banned_token_ids.end());

        const SamplerConfig scfg = resolve_sampler(session.config.sampler, request);
        if (!std::isfinite(scfg.temperature) || !std::isfinite(scfg.top_p) ||
            !std::isfinite(scfg.min_p) || !std::isfinite(scfg.banned_token_bias) ||
            scfg.banned_token_bias >= 0.0f ||
            ((scfg.mode == "standard" || scfg.mode == "dry") &&
                (scfg.top_k < 1 || scfg.top_p <= 0.0f || scfg.top_p > 1.0f)) ||
            (scfg.mode == "standard" && scfg.temperature <= 0.0f)) {
            return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                "Invalid sampler override parameters");
        }
        std::unique_ptr<SamplerPipeline> sampler;
        try {
            sampler = std::make_unique<SamplerPipeline>(
                scfg, llama_model_get_vocab(session.model->raw()), request.grammar_gbnf,
                request.grammar_root, banned_token_ids);
        } catch (const std::exception& e) {
            return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                std::string("Invalid sampler or generation constraint: ") + e.what());
        }

        size_t anchor_token_pos = 0;
        const bool reset_generate = request.reset_generate;
        const uint32_t anchor_turn = request.anchor_turn;

        if (request.prepare_prefix_only && (anchor_turn == 0 || !reset_generate || request.max_tokens != 0)) {
            return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                "Prefix preparation requires an anchored chat request with max_tokens=0");
        }
        const bool persist_prefix = session.config.persistent_cache ||
            (request.prepare_prefix_only && !engine_cfg.session_cache_path.empty());
        if (anchor_turn > 0 && !reset_generate) {
            return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                "anchor_turn greater than 0 requires reset_generate=true");
        }
        if (session.config.persistent_cache && (!reset_generate || anchor_turn == 0)) {
            return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                "persistent cache requires reset_generate=true and anchor_turn greater than 0");
        }
        if (session.config.persistent_cache && engine_cfg.session_cache_path.empty()) {
            return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                "engine.session_cache_path is required when persistent_cache is enabled");
        }

        if (reset_generate && anchor_turn > 0) {
            if (messages.empty()) {
                return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                    "anchor_turn requires chat messages, not a plain prompt");
            }
            size_t anchor_message_index = messages.size();
            uint32_t user_turn = 0;
            for (size_t i = 0; i < messages.size(); ++i) {
                if (messages[i].role == "user" && ++user_turn == anchor_turn) {
                    anchor_message_index = i;
                    break;
                }
            }
            if (anchor_message_index == messages.size()) {
                return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                    "anchor_turn exceeds the number of user turns in the request");
            }
            if (!session.kv_tokens.empty() || persist_prefix || request.prepare_prefix_only) {
                std::vector<GenerationRequest::ChatMessage> prefix_messages(
                    messages.begin(), messages.begin() + anchor_message_index);
                const std::string prefix_text = apply_chat_template(session, prefix_messages, request, false);
                const auto prefix_tokens = Tokenizer(session.model).tokenize(prefix_text, false, true);
                // A template may render the prefix differently when more turns follow
                // (for example, by adding an assistant header). Use the exact common
                // token prefix as the safe KV boundary; never retain tokens that differ.
                while (anchor_token_pos < prefix_tokens.size() && anchor_token_pos < tokens.size() &&
                       prefix_tokens[anchor_token_pos] == tokens[anchor_token_pos]) {
                    ++anchor_token_pos;
                }
            }
        }

        if (request.prepare_prefix_only) tokens.resize(anchor_token_pos);

        auto is_aborted = [&]() {
            return (request.abort_signal && request.abort_signal->load(std::memory_order_relaxed)) ||
                   (runtime_abort && runtime_abort->load(std::memory_order_relaxed));
        };

        const auto cache_lookup_start = Clock::now();
        size_t persistent_reused_tokens = 0;
        bool persistent_cache_hit = false;
        if (persist_prefix) {
            std::vector<int32_t> expected_prefix(tokens.begin(), tokens.begin() + anchor_token_pos);
            PersistentCacheEntry entry;
            PersistentCacheMetadata metadata;
            metadata.session_id = session.session_id;
            metadata.model_path = session.model->path();
            metadata.system_prompt = session.config.system_prompt;
            metadata.chat_template = session.config.chat_template;
            metadata.thinking_mode = session.config.thinking_mode;
            metadata.reasoning_format = session.config.reasoning_format;
            metadata.model_size = std::filesystem::file_size(session.model->path());
            metadata.model_mtime = utils::file_mtime(session.model->path());
            metadata.context_size = session.config.context.n_ctx;
            metadata.type_k = session.config.context.type_k;
            metadata.type_v = session.config.context.type_v;
            metadata.flash_attn = session.config.context.flash_attn;
            metadata.anchor_turn = anchor_turn;

            const std::string session_cache_file = utils::make_session_cache_file(
                engine_cfg.session_cache_path, session.model->path(), session.session_id);
            if (PromptCacheManager::instance().load_persistent(
                    session_cache_file, metadata, expected_prefix, entry)) {
                session.context->clear_kv();
                if (session.context->restore_state(entry.state)) {
                    persistent_reused_tokens = entry.tokens.size();
                    session.kv_tokens = std::move(entry.tokens);
                    persistent_cache_hit = true;
                } else {
                    session.context->clear_kv();
                    session.kv_tokens.clear();
                }
            }
        }
        const double cache_lookup_ms = persist_prefix ?
            std::chrono::duration<double, std::milli>(Clock::now() - cache_lookup_start).count() : 0.0;

        size_t reused_tokens = 0;
        std::vector<int32_t> tokens_to_decode;
        int32_t decode_pos = 0;

        if (reset_generate && anchor_turn == 0) {
            session.context->clear_kv();
            session.kv_tokens.clear();
            tokens_to_decode = tokens;
        } else {
            if (reset_generate && anchor_turn > 0 && !session.kv_tokens.empty()) {
                const size_t check_count = std::min(anchor_token_pos, session.kv_tokens.size());
                const bool cached_prefix_matches = std::equal(
                    session.kv_tokens.begin(), session.kv_tokens.begin() + check_count, tokens.begin());
                if (!cached_prefix_matches) {
                    session.context->clear_kv();
                    session.kv_tokens.clear();
                } else if (session.kv_tokens.size() > anchor_token_pos) {
                    const bool removed = llama_memory_seq_rm(
                        llama_get_memory(session.context->raw_ctx()), 0,
                        static_cast<llama_pos>(anchor_token_pos), -1);
                    if (!removed) {
                        session.context->clear_kv();
                        session.kv_tokens.clear();
                    } else {
                        session.kv_tokens.resize(anchor_token_pos);
                    }
                }
            }

            if (!session.kv_tokens.empty()) {
                size_t common_len = 0;
                const size_t max_common = std::min(session.kv_tokens.size(), tokens.size());
                while (common_len < max_common && session.kv_tokens[common_len] == tokens[common_len]) {
                    ++common_len;
                }

                if (common_len == session.kv_tokens.size()) {
                    // Pastikan minimal 1 token di-decode agar logits posisi terakhir tersedia
                    if (!request.prepare_prefix_only && tokens.size() == session.kv_tokens.size() && !tokens.empty()) {
                        const size_t trim_pos = session.kv_tokens.size() - 1;
                        if (llama_memory_seq_rm(
                                llama_get_memory(session.context->raw_ctx()), 0,
                                static_cast<llama_pos>(trim_pos), -1)) {
                            session.kv_tokens.resize(trim_pos);
                        } else {
                            session.context->clear_kv();
                            session.kv_tokens.clear();
                        }
                    }
                    reused_tokens = session.kv_tokens.size();
                    decode_pos = static_cast<int32_t>(session.kv_tokens.size());
                    tokens_to_decode.assign(tokens.begin() + session.kv_tokens.size(), tokens.end());
                } else if (!messages.empty() || anchor_turn > 0) {
                    // Pada chat messages / anchor_turn, pangkas KV ke common prefix
                    // agar tidak menduplikasi riwayat percakapan di KV cache.
                    size_t keep_len = common_len;
                    if (keep_len == tokens.size() && keep_len > 0) {
                        --keep_len;
                    }
                    if (keep_len > 0 && llama_memory_seq_rm(
                            llama_get_memory(session.context->raw_ctx()), 0,
                            static_cast<llama_pos>(keep_len), -1)) {
                        session.kv_tokens.resize(keep_len);
                    } else {
                        session.context->clear_kv();
                        session.kv_tokens.clear();
                    }
                    reused_tokens = session.kv_tokens.size();
                    decode_pos = static_cast<int32_t>(session.kv_tokens.size());
                    tokens_to_decode.assign(tokens.begin() + session.kv_tokens.size(), tokens.end());
                } else {
                    // Plain prompt continuation (reset_generate=false, tanpa chat messages)
                    reused_tokens = session.kv_tokens.size();
                    decode_pos = static_cast<int32_t>(session.kv_tokens.size());
                    tokens_to_decode = tokens;
                }
            } else {
                reused_tokens = 0;
                decode_pos = 0;
                tokens_to_decode = tokens;
            }
        }

        if (session.kv_tokens.size() + tokens_to_decode.size() >= session.config.context.n_ctx) {
            result.finish_reason = FinishReason::ContextLimit;
            return Result<GenerationResult>::error(OperationStatus::ErrorTokenLimit,
                "Prompt melebihi batas n_ctx context");
        }

        if (is_aborted()) {
            result.finish_reason = FinishReason::Cancelled;
            result.success = true;
            return Result<GenerationResult>::success(std::move(result));
        }

        const auto prefill_start = Clock::now();
        // Menggunakan chunked prefill aman dari ExecutionContext::decode_tokens
        if (!tokens_to_decode.empty()) {
            const bool decoded = session.context->decode_tokens(
                tokens_to_decode, decode_pos,
                request.abort_signal ? request.abort_signal.get() : nullptr,
                runtime_abort);
            if (!decoded) {
                session.context->clear_kv();
                session.kv_tokens.clear();
                if (is_aborted()) {
                    result.finish_reason = FinishReason::Cancelled;
                    result.success = true;
                    return Result<GenerationResult>::success(std::move(result));
                }
                return Result<GenerationResult>::error(OperationStatus::ErrorInternal, "Gagal decode prompt");
            }
        }
        const double prefill_ms = std::chrono::duration<double, std::milli>(Clock::now() - prefill_start).count();
        const double prompt_time_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - prompt_stage_start).count();
        session.kv_tokens.insert(session.kv_tokens.end(), tokens_to_decode.begin(), tokens_to_decode.end());

        // Persist hanya bila prefix cache belum ada/belum cocok dari load_persistent
        if (persist_prefix && !persistent_cache_hit && anchor_token_pos > 0) {
            std::vector<uint8_t> prefix_state;
            if (request.prepare_prefix_only) {
                // Context already ends at the exact prefix boundary.
                session.context->save_state(prefix_state);
            } else {
                std::vector<uint8_t> full_state;
                if (!session.context->save_state(full_state)) {
                    return Result<GenerationResult>::error(OperationStatus::ErrorInternal,
                        "Failed to snapshot generation state for persistent cache");
                }
                bool trimmed = true;
                if (session.kv_tokens.size() > anchor_token_pos) {
                    trimmed = llama_memory_seq_rm(llama_get_memory(session.context->raw_ctx()), 0,
                        static_cast<llama_pos>(anchor_token_pos), -1);
                }
                const bool prefix_saved = trimmed && session.context->save_state(prefix_state);
                const bool full_state_restored = session.context->restore_state(full_state);
                if (!trimmed || !prefix_saved || !full_state_restored) {
                    session.context->clear_kv();
                    session.kv_tokens.clear();
                    return Result<GenerationResult>::error(OperationStatus::ErrorInternal,
                        "Failed to snapshot stable prefix for persistent cache");
                }
            }
            PersistentCacheEntry entry;
            entry.tokens.assign(tokens.begin(), tokens.begin() + anchor_token_pos);
            entry.state = std::move(prefix_state);
            PersistentCacheMetadata metadata;
            metadata.session_id = session.session_id;
            metadata.model_path = session.model->path();
            metadata.system_prompt = session.config.system_prompt;
            metadata.chat_template = session.config.chat_template;
            metadata.thinking_mode = session.config.thinking_mode;
            metadata.reasoning_format = session.config.reasoning_format;
            metadata.model_size = std::filesystem::file_size(session.model->path());
            metadata.model_mtime = utils::file_mtime(session.model->path());
            metadata.context_size = session.config.context.n_ctx;
            metadata.type_k = session.config.context.type_k;
            metadata.type_v = session.config.context.type_v;
            metadata.flash_attn = session.config.context.flash_attn;
            metadata.anchor_turn = anchor_turn;

            const std::string session_cache_file = utils::make_session_cache_file(
                engine_cfg.session_cache_path, session.model->path(), session.session_id);
            PromptCacheManager::instance().save_persistent(session_cache_file, metadata, entry);
        }

        sampler->accept_prompt(session.kv_tokens);

        // 7. Inisialisasi Loop Generasi & Stream Buffer
        std::string raw_output;
        std::string reasoning_accumulated;
        int32_t generated_tokens_count = 0;
        int32_t pos = static_cast<int32_t>(session.kv_tokens.size());

        auto content_emitter = [&](const std::string& piece) {
            if (stream && request.on_token) request.on_token(piece);
        };
        StreamBuffer stream_buffer(request.stop_strings, content_emitter);

        auto emit_content = [&](const std::string& seg) -> bool {
            std::string matched_stop;
            if (stream_buffer.process_piece(seg, raw_output, matched_stop)) {
                result.finish_reason = FinishReason::StopString;
                result.matched_stop_string = matched_stop;
                return true;
            }
            return false;
        };

        auto emit_reasoning = [&](const std::string& seg) -> bool {
            reasoning_accumulated += seg;
            if (stream && request.on_reasoning) request.on_reasoning(seg);
            if (!request.strip_thinking) return emit_content(seg);
            return false;
        };

        // Deteksi apakah chat template / prompt sudah membuka <think> di akhir prompt
        auto ends_with_open_think = [](const std::string& text) -> bool {
            size_t end = text.size();
            while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\n' ||
                               text[end - 1] == '\r' || text[end - 1] == '\t')) {
                --end;
            }
            if (end < kThinkOpen.size()) return false;
            return text.compare(end - kThinkOpen.size(), kThinkOpen.size(), kThinkOpen) == 0;
        };

        // Stateful tag buffer untuk menangani token boundary pada <think> dan </think>
        std::string tag_buf;
        bool in_thinking = false;
        if (session.config.thinking_mode != "disabled" ||
            request.continue_final_message == "reasoning") {
            if (ends_with_open_think(prompt_text)) {
                in_thinking = true;
            } else if (!messages.empty() && messages.back().role == "assistant" &&
                       request.continue_final_message != "none" &&
                       messages.back().content.empty() &&
                       !messages.back().reasoning_content.empty()) {
                const size_t last_open = prompt_text.rfind(kThinkOpen);
                const size_t last_close = prompt_text.rfind(kThinkClose);
                if (last_open != std::string::npos &&
                    (last_close == std::string::npos || last_close < last_open)) {
                    in_thinking = true;
                }
            }
        }

        auto process_piece = [&](const std::string& piece) -> bool {
            tag_buf += piece;

            while (!tag_buf.empty()) {
                if (!in_thinking) {
                    const size_t tag_pos = tag_buf.find(kThinkOpen);
                    if (tag_pos != std::string::npos) {
                        if (tag_pos > 0) {
                            if (emit_content(tag_buf.substr(0, tag_pos))) return true;
                        }
                        in_thinking = true;
                        if (!request.strip_thinking) {
                            if (emit_content(kThinkOpen)) return true;
                        }
                        tag_buf.erase(0, tag_pos + kThinkOpen.size());
                        continue;
                    }

                    size_t hold_len = 0;
                    const size_t max_check = std::min(tag_buf.size(), kThinkOpen.size() - 1);
                    for (size_t len = max_check; len >= 1; --len) {
                        if (tag_buf.compare(tag_buf.size() - len, len, kThinkOpen, 0, len) == 0) {
                            hold_len = len;
                            break;
                        }
                    }

                    if (tag_buf.size() > hold_len) {
                        const size_t emit_len = tag_buf.size() - hold_len;
                        if (emit_content(tag_buf.substr(0, emit_len))) return true;
                        tag_buf.erase(0, emit_len);
                    }
                    break;
                } else {
                    const size_t tag_pos = tag_buf.find(kThinkClose);
                    if (tag_pos != std::string::npos) {
                        if (tag_pos > 0) {
                            if (emit_reasoning(tag_buf.substr(0, tag_pos))) return true;
                        }
                        in_thinking = false;
                        if (!request.strip_thinking) {
                            if (emit_content(kThinkClose)) return true;
                        }
                        tag_buf.erase(0, tag_pos + kThinkClose.size());
                        continue;
                    }

                    size_t hold_len = 0;
                    const size_t max_check = std::min(tag_buf.size(), kThinkClose.size() - 1);
                    for (size_t len = max_check; len >= 1; --len) {
                        if (tag_buf.compare(tag_buf.size() - len, len, kThinkClose, 0, len) == 0) {
                            hold_len = len;
                            break;
                        }
                    }

                    if (tag_buf.size() > hold_len) {
                        const size_t emit_len = tag_buf.size() - hold_len;
                        if (emit_reasoning(tag_buf.substr(0, emit_len))) return true;
                        tag_buf.erase(0, emit_len);
                    }
                    break;
                }
            }
            return false;
        };

        const auto generation_start = Clock::now();
        Clock::time_point first_token_time;
        bool first_token_recorded = false;

        result.finish_reason = FinishReason::Length; // Default jika mencapai max_tokens

        int32_t last_token = -1;
        int32_t repeat_streak = 0;
        const int32_t max_repeat = session.config.generation.max_token_repeat_streak;

        for (int i = 0; i < request.max_tokens; ++i) {
            // A. Cek Pembatalan (Abort Signal)
            if (is_aborted()) {
                result.finish_reason = FinishReason::Cancelled;
                break;
            }

            // B. Cek Batas Context
            if (session.kv_tokens.size() >= session.config.context.n_ctx) {
                result.finish_reason = FinishReason::ContextLimit;
                break;
            }

            // C. Sampling Token
            int32_t t = sampler->sample(session.context->raw_ctx());
            if (t < 0) {
                return Result<GenerationResult>::error(OperationStatus::ErrorInternal,
                    "Sampler gagal menghasilkan token valid");
            }

            // D. Cek End of Generation (EOS)
            if (tok.is_eog(t)) {
                result.finish_reason = FinishReason::EOG;
                break;
            }

            if (!first_token_recorded) {
                first_token_time = Clock::now();
                first_token_recorded = true;
            }

            // E. Cek Repetition Streak Limit
            if (max_repeat > 0) {
                if (t == last_token) {
                    if (++repeat_streak >= max_repeat) {
                        result.finish_reason = FinishReason::EOG; // Stop degenerasi berulang
                        break;
                    }
                } else {
                    last_token = t;
                    repeat_streak = 1;
                }
            }

            ++generated_tokens_count;
            result.generated_tokens.push_back(t);

            std::string piece = tok.token_to_piece(t);

            // F. Filter Thinking Mode + G. Stop-String Buffer
            if (process_piece(piece)) break;

            // H. Decode Token ke KV Context
            if (!session.context->decode_tokens({t}, pos)) {
                session.context->clear_kv();
                session.kv_tokens.clear();
                return Result<GenerationResult>::error(OperationStatus::ErrorInternal, "Gagal decode token generasi");
            }
            session.kv_tokens.push_back(t);
            ++pos;
        }

        // Flush sisa buffer tag yang belum terproses saat loop selesai
        if (!tag_buf.empty() && result.finish_reason != FinishReason::StopString) {
            if (in_thinking) {
                emit_reasoning(tag_buf);
            } else {
                emit_content(tag_buf);
            }
            tag_buf.clear();
        }

        if (result.finish_reason != FinishReason::StopString) {
            stream_buffer.flush_remaining();
        }

        const double generation_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - generation_start).count();

        // 8. Finalisasi Teks Output & Reasoning
        result.text = std::move(raw_output);
        result.reasoning_text = std::move(reasoning_accumulated);

        // Fallback cleaning bila strip_thinking aktif dan tag masih tersisa.
        if (request.strip_thinking && !result.text.empty()) {
            const size_t start_think = result.text.find(kThinkOpen);
            const size_t end_think = result.text.find(kThinkClose, start_think == std::string::npos ? 0 : start_think);
            if (start_think != std::string::npos && end_think != std::string::npos) {
                result.text.erase(start_think, (end_think + kThinkClose.size()) - start_think);
            }
        }

        // 9. Metrik Transparansi Lengkap
        if (collect_metrics) {
            result.metrics.prompt_tokens = static_cast<int32_t>(tokens.size());
            result.metrics.prompt_time_ms = prompt_time_ms;
            result.metrics.prefill_tps = prefill_ms > 0.0 ?
                tokens_to_decode.size() * 1000.0 / prefill_ms : 0.0;
            result.metrics.gen_tokens = generated_tokens_count;
            result.metrics.gen_time_ms = generation_ms;
            result.metrics.generation_tps = generation_ms > 0.0 ?
                generated_tokens_count * 1000.0 / generation_ms : 0.0;
            result.metrics.ttft_ms = first_token_recorded ?
                std::chrono::duration<double, std::milli>(first_token_time - prompt_stage_start).count() : 0.0;
            result.metrics.total_time_ms = std::chrono::duration<double, std::milli>(
                Clock::now() - total_start).count();
            result.metrics.cache_hit = reused_tokens > 0;
            result.metrics.reused_tokens = reused_tokens;
            result.metrics.reuse_time_ms = cache_lookup_ms;
            result.metrics.reuse_tps = cache_lookup_ms > 0.0 ?
                persistent_reused_tokens * 1000.0 / cache_lookup_ms : 0.0;
            result.metrics.context_size = session.config.context.n_ctx;
            result.metrics.context_usage_percent = session.config.context.n_ctx == 0 ? 0.0 :
                100.0 * static_cast<double>(session.kv_tokens.size()) / session.config.context.n_ctx;
        }

        result.success = true;
        return Result<GenerationResult>::success(std::move(result));
    } catch (const std::exception& e) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInternal, std::string("Generate failed: ") + e.what());
    }
}

} // namespace simulacrum::engine