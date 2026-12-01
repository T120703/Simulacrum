// modules/runtime-engine/src/generation/batch_generation_pipeline.cpp
#include "generation/batch_generation_pipeline.hpp"
#include "generation/generation_pipeline.hpp"
#include "generation/stream_buffer.hpp"
#include "model/tokenizer.hpp"

#include "llama.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <queue>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::engine {

namespace {

const std::string kThinkOpen  = std::string("<") + "think>";
const std::string kThinkClose = std::string("</") + "think>";

SamplerConfig resolve_item_sampler(const LlmConfig::Sampler& s, const GenerationRequest& req) {
    SamplerConfig cfg;
    cfg.mode               = s.mode;
    cfg.temperature        = req.temperature_override.value_or(s.temperature);
    cfg.top_p              = req.top_p_override.value_or(s.top_p);
    cfg.min_p              = s.min_p;
    cfg.top_k              = req.top_k_override.value_or(s.top_k);
    cfg.penalty_last_n     = s.penalty_last_n;
    cfg.penalty_repeat     = s.penalty_repeat;
    cfg.penalty_freq       = s.penalty_freq;
    cfg.penalty_present    = s.penalty_present;
    cfg.seed               = s.seed;
    cfg.mirostat_tau       = s.mirostat_tau;
    cfg.mirostat_eta       = s.mirostat_eta;
    cfg.dry_multiplier     = s.dry_multiplier;
    cfg.dry_base           = s.dry_base;
    cfg.dry_allowed_length = s.dry_allowed_length;
    cfg.dry_penalty_last_n = s.dry_penalty_last_n;
    cfg.banned_token_bias  = s.banned_token_bias;
    return cfg;
}

bool sampler_config_valid(const SamplerConfig& cfg) {
    return std::isfinite(cfg.temperature) && std::isfinite(cfg.top_p) &&
           std::isfinite(cfg.min_p) && std::isfinite(cfg.banned_token_bias) &&
           cfg.banned_token_bias < 0.0f &&
           !((cfg.mode == "standard" || cfg.mode == "dry") &&
             (cfg.top_k < 1 || cfg.top_p <= 0.0f || cfg.top_p > 1.0f)) &&
           !(cfg.mode == "standard" && cfg.temperature <= 0.0f);
}

bool ends_with_open_think(const std::string& text) {
    size_t end = text.size();
    while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\n' ||
                       text[end - 1] == '\r' || text[end - 1] == '\t')) {
        --end;
    }
    if (end < kThinkOpen.size()) return false;
    return text.compare(end - kThinkOpen.size(), kThinkOpen.size(), kThinkOpen) == 0;
}

struct ActiveSlot {
    enum class Phase { Prefilling, Decoding };

    size_t                   input_index = 0;
    int32_t                  seq_id = 0;
    Phase                    phase = Phase::Prefilling;
    LlmConfig                item_config;
    const GenerationRequest* req = nullptr;

    std::vector<int32_t>     prompt_tokens;
    size_t                   prompt_offset = 0;
    int32_t                  pos = 0;
    size_t                   kv_tokens_used = 0;
    int32_t                  pending_token = -1;
    int32_t                  generated_count = 0;
    int32_t                  last_token = -1;
    int32_t                  repeat_streak = 0;
    int32_t                  batch_logit_idx = -1;

    // Stateful <think> parser per slot.
    std::string              tag_buf;
    bool                     in_thinking = false;
    bool                     stream_enabled = false;

    std::unique_ptr<SamplerPipeline> sampler;
    std::unique_ptr<StreamBuffer>    stream_buf;
    GenerationResult                 result;

    std::chrono::steady_clock::time_point start_time;
    std::chrono::steady_clock::time_point gen_start_time;
    std::chrono::steady_clock::time_point first_token_time;
    bool                     first_token_recorded = false;

    bool emit_content(const std::string& seg) {
        std::string matched;
        if (stream_buf->process_piece(seg, result.text, matched)) {
            result.finish_reason = FinishReason::StopString;
            result.matched_stop_string = matched;
            return true;
        }
        return false;
    }

    bool emit_reasoning(const std::string& seg) {
        result.reasoning_text += seg;
        if (stream_enabled && req->on_reasoning) req->on_reasoning(seg);
        if (!req->strip_thinking) return emit_content(seg);
        return false;
    }

    // Mengembalikan true bila stop string terpicu.
    bool process_piece(const std::string& piece) {
        tag_buf += piece;
        while (!tag_buf.empty()) {
            if (!in_thinking) {
                const size_t tag_pos = tag_buf.find(kThinkOpen);
                if (tag_pos != std::string::npos) {
                    if (tag_pos > 0 && emit_content(tag_buf.substr(0, tag_pos))) return true;
                    in_thinking = true;
                    if (!req->strip_thinking && emit_content(kThinkOpen)) return true;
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
            }

            const size_t tag_pos = tag_buf.find(kThinkClose);
            if (tag_pos != std::string::npos) {
                if (tag_pos > 0 && emit_reasoning(tag_buf.substr(0, tag_pos))) return true;
                in_thinking = false;
                if (!req->strip_thinking && emit_content(kThinkClose)) return true;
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
        return false;
    }
};

} // namespace

void BatchGenerationPipeline::execute_multi_sequence(
    GenerationSession& session,
    const std::vector<MultiSeqSlotInput>& inputs,
    bool stream,
    bool collect_metrics,
    bool fail_fast,
    std::vector<BatchGenerationResult::Item>& out_items,
    const std::shared_ptr<std::atomic<bool>>& batch_abort,
    const std::atomic<bool>* runtime_abort) {

    using Clock = std::chrono::steady_clock;

    auto mark_error = [&](size_t idx, OperationStatus st, const std::string& msg) {
        auto& item = out_items[idx];
        item.input_index   = idx;
        item.status        = st;
        item.error_message = msg;
        item.generation.success = false;
        if (fail_fast && batch_abort) {
            batch_abort->store(true, std::memory_order_relaxed);
        }
    };

    if (!session.valid() || !session.context || !session.model) {
        for (const auto& in : inputs) {
            mark_error(in.input_index, OperationStatus::ErrorNotReady,
                       session.load_error.empty() ? "Sesi belum siap untuk batch generation"
                                                  : session.load_error);
        }
        return;
    }

    const uint32_t n_seq_max   = std::max<uint32_t>(1, session.context->n_seq_max());
    const uint32_t n_ctx       = session.context->n_ctx();
    const uint32_t n_batch     = std::max<uint32_t>(1, session.context->n_batch());
    const bool     unified     = session.context->kv_unified();
    const uint32_t per_seq_ctx = unified ? n_ctx : std::max<uint32_t>(1, n_ctx / n_seq_max);

    session.context->clear_kv();
    session.kv_tokens.clear();

    Tokenizer tok(session.model);
    const llama_vocab* vocab = llama_model_get_vocab(session.model->raw());

    // 1. Tokenisasi & validasi per slot; error diisolasi ke out_items[input_index].
    std::queue<std::unique_ptr<ActiveSlot>> pending_queue;
    for (const auto& in : inputs) {
        if (!in.request || !in.request->valid() || in.request->max_tokens < 0) {
            mark_error(in.input_index, OperationStatus::ErrorInvalidConfig,
                       "GenerationRequest tidak valid atau max_tokens < 0");
            continue;
        }
        const auto& req = *in.request;

        try {
            auto msgs = req.messages;
            std::string prompt_text = req.prompt;
            if (!msgs.empty()) {
                if (!in.item_config.system_prompt.empty()) {
                    auto sys_it = std::find_if(msgs.begin(), msgs.end(), [](const auto& m) {
                        return m.role == "system";
                    });
                    if (sys_it == msgs.end()) {
                        GenerationRequest::ChatMessage sm;
                        sm.role = "system";
                        sm.content = in.item_config.system_prompt;
                        msgs.insert(msgs.begin(), std::move(sm));
                    } else if (sys_it->content != in.item_config.system_prompt) {
                        sys_it->content = in.item_config.system_prompt + "\n\n" + sys_it->content;
                    }
                }
                prompt_text = GenerationPipeline::apply_chat_template(
                    session.model, in.item_config, msgs, req, true);
            } else if (!in.item_config.system_prompt.empty()) {
                prompt_text = in.item_config.system_prompt + "\n\n" + req.prompt;
            }

            auto tokens = tok.tokenize(prompt_text, false, true);
            if (tokens.empty()) {
                mark_error(in.input_index, OperationStatus::ErrorInternal, "Tokenisasi 0 token");
                continue;
            }
            if (tokens.size() >= per_seq_ctx) {
                mark_error(in.input_index, OperationStatus::ErrorTokenLimit,
                           "Prompt melebihi batas n_ctx per sequence");
                continue;
            }

            std::vector<llama_token> banned_ids;
            for (const auto& b : req.banned_tokens) {
                if (b.empty()) throw std::runtime_error("banned_tokens tidak boleh kosong");
                auto ids = tok.tokenize(b, false, true);
                if (ids.empty()) throw std::runtime_error("gagal tokenisasi banned_tokens");
                banned_ids.insert(banned_ids.end(), ids.begin(), ids.end());
            }
            std::sort(banned_ids.begin(), banned_ids.end());
            banned_ids.erase(std::unique(banned_ids.begin(), banned_ids.end()), banned_ids.end());

            const SamplerConfig scfg = resolve_item_sampler(in.item_config.sampler, req);
            if (!sampler_config_valid(scfg)) {
                throw std::runtime_error("Sampler override tidak valid");
            }

            auto slot = std::make_unique<ActiveSlot>();
            slot->input_index    = in.input_index;
            slot->item_config    = in.item_config;
            slot->req            = &req;
            slot->prompt_tokens  = std::move(tokens);
            slot->stream_enabled = stream;
            slot->sampler        = std::make_unique<SamplerPipeline>(
                scfg, vocab, req.grammar_gbnf, req.grammar_root, banned_ids);
            slot->stream_buf     = std::make_unique<StreamBuffer>(
                req.stop_strings,
                [stream, &req](const std::string& piece) {
                    if (stream && req.on_token) req.on_token(piece);
                });

            if (in.item_config.thinking_mode != "disabled" ||
                req.continue_final_message == "reasoning") {
                if (ends_with_open_think(prompt_text)) {
                    slot->in_thinking = true;
                } else if (!msgs.empty() && msgs.back().role == "assistant" &&
                           req.continue_final_message != "none" &&
                           msgs.back().content.empty() &&
                           !msgs.back().reasoning_content.empty()) {
                    const size_t lo = prompt_text.rfind(kThinkOpen);
                    const size_t lc = prompt_text.rfind(kThinkClose);
                    if (lo != std::string::npos && (lc == std::string::npos || lc < lo)) {
                        slot->in_thinking = true;
                    }
                }
            }

            if (req.on_prompt_ready) req.on_prompt_ready(slot->prompt_tokens.size());
            pending_queue.push(std::move(slot));
        } catch (const std::exception& e) {
            mark_error(in.input_index, OperationStatus::ErrorInvalidConfig, e.what());
        }
    }

    // 2. Pool seq_id (0 .. n_seq_max - 1).
    std::vector<int32_t> free_seq_ids;
    free_seq_ids.reserve(n_seq_max);
    for (int32_t s = static_cast<int32_t>(n_seq_max) - 1; s >= 0; --s) {
        free_seq_ids.push_back(s);
    }

    std::vector<std::unique_ptr<ActiveSlot>> active;
    size_t total_kv_used = 0;

    auto is_aborted = [&](const ActiveSlot& s) {
        return (batch_abort && batch_abort->load(std::memory_order_relaxed)) ||
               (runtime_abort && runtime_abort->load(std::memory_order_relaxed)) ||
               (s.req->abort_signal && s.req->abort_signal->load(std::memory_order_relaxed));
    };

    auto finalize_slot = [&](std::unique_ptr<ActiveSlot> s, OperationStatus st,
                             const std::string& err_msg) {
        if (st == OperationStatus::Success) {
            if (!s->tag_buf.empty() && s->result.finish_reason != FinishReason::StopString) {
                if (s->in_thinking) s->emit_reasoning(s->tag_buf);
                else                s->emit_content(s->tag_buf);
                s->tag_buf.clear();
            }
            if (s->result.finish_reason != FinishReason::StopString) {
                s->stream_buf->flush_remaining();
            }
            if (s->req->strip_thinking && !s->result.text.empty()) {
                const size_t st_pos = s->result.text.find(kThinkOpen);
                const size_t en_pos = s->result.text.find(
                    kThinkClose, st_pos == std::string::npos ? 0 : st_pos);
                if (st_pos != std::string::npos && en_pos != std::string::npos) {
                    s->result.text.erase(st_pos, (en_pos + kThinkClose.size()) - st_pos);
                }
            }
        }

        session.context->remove_seq_kv(s->seq_id, -1, -1);
        total_kv_used -= std::min(total_kv_used, s->kv_tokens_used);
        free_seq_ids.push_back(s->seq_id);

        if (collect_metrics && st == OperationStatus::Success) {
            const auto now = Clock::now();
            auto& m = s->result.metrics;
            m.prompt_tokens  = static_cast<int32_t>(s->prompt_tokens.size());
            m.gen_tokens     = s->generated_count;
            m.total_time_ms  = std::chrono::duration<double, std::milli>(now - s->start_time).count();
            m.gen_time_ms    = s->first_token_recorded
                ? std::chrono::duration<double, std::milli>(now - s->gen_start_time).count() : 0.0;
            m.generation_tps = m.gen_time_ms > 0.0 ? (m.gen_tokens * 1000.0 / m.gen_time_ms) : 0.0;
            m.ttft_ms        = s->first_token_recorded
                ? std::chrono::duration<double, std::milli>(s->first_token_time - s->start_time).count() : 0.0;
            m.context_size   = n_ctx;
            m.context_usage_percent = n_ctx == 0 ? 0.0
                : 100.0 * static_cast<double>(std::min<size_t>(s->kv_tokens_used, n_ctx)) /
                  static_cast<double>(n_ctx);
        }

        if (!err_msg.empty()) s->result.error_message = err_msg;
        s->result.success = (st == OperationStatus::Success);
        auto& dst = out_items[s->input_index];
        dst.input_index   = s->input_index;
        dst.status        = st;
        dst.error_message = err_msg;
        dst.generation    = std::move(s->result);

        if (fail_fast && st != OperationStatus::Success && batch_abort) {
            batch_abort->store(true, std::memory_order_relaxed);
        }
    };

    // 3. Continuous batching: prefill + decode gabungan per llama_decode.
    std::vector<BatchTokenItem> batch_items;
    batch_items.reserve(n_batch);

    while (!pending_queue.empty() || !active.empty()) {
        // A. Admit slot baru selama seq_id bebas & KV unified cukup.
        while (!pending_queue.empty() && !free_seq_ids.empty()) {
            if ((batch_abort && batch_abort->load(std::memory_order_relaxed)) ||
                (runtime_abort && runtime_abort->load(std::memory_order_relaxed))) {
                auto cancelled = std::move(pending_queue.front());
                pending_queue.pop();
                cancelled->result.finish_reason = FinishReason::Cancelled;
                cancelled->result.success = true;
                auto& dst = out_items[cancelled->input_index];
                dst.input_index = cancelled->input_index;
                dst.status = OperationStatus::Success;
                dst.generation = std::move(cancelled->result);
                continue;
            }

            const size_t need = pending_queue.front()->prompt_tokens.size() + 1;
            if (unified && !active.empty() && (total_kv_used + need >= n_ctx)) break;
            if (unified && active.empty() && need >= n_ctx) {
                auto bad = std::move(pending_queue.front());
                pending_queue.pop();
                mark_error(bad->input_index, OperationStatus::ErrorTokenLimit,
                           "Prompt melebihi kapasitas n_ctx");
                continue;
            }

            auto next = std::move(pending_queue.front());
            pending_queue.pop();
            next->seq_id     = free_seq_ids.back();
            free_seq_ids.pop_back();
            next->start_time = Clock::now();
            active.push_back(std::move(next));
        }

        if (active.empty()) break;

        // B. Susun 1 batch: decode 1 token/slot dulu, sisa ruang untuk prefill.
        batch_items.clear();
        for (auto& s : active) s->batch_logit_idx = -1;

        for (auto& s : active) {
            if (s->phase != ActiveSlot::Phase::Decoding) continue;
            if (batch_items.size() >= n_batch) break;
            s->batch_logit_idx = static_cast<int32_t>(batch_items.size());
            batch_items.push_back({s->pending_token, s->pos, s->seq_id, true});
            s->pos += 1;
            s->kv_tokens_used += 1;
            total_kv_used += 1;
        }

        for (auto& s : active) {
            if (s->phase != ActiveSlot::Phase::Prefilling) continue;
            if (batch_items.size() >= n_batch) break;

            const size_t rem   = s->prompt_tokens.size() - s->prompt_offset;
            const size_t space = n_batch - batch_items.size();
            const size_t chunk = std::min(rem, space);

            for (size_t k = 0; k < chunk; ++k) {
                const bool is_last = (s->prompt_offset + k + 1 == s->prompt_tokens.size());
                if (is_last) s->batch_logit_idx = static_cast<int32_t>(batch_items.size());
                batch_items.push_back({
                    s->prompt_tokens[s->prompt_offset + k],
                    s->pos,
                    s->seq_id,
                    is_last
                });
                s->pos += 1;
                s->kv_tokens_used += 1;
                total_kv_used += 1;
            }
            s->prompt_offset += chunk;
            if (s->prompt_offset == s->prompt_tokens.size()) {
                s->sampler->accept_prompt(s->prompt_tokens);
                s->phase = ActiveSlot::Phase::Decoding;
                s->gen_start_time = Clock::now();
            }
        }

        // C. Satu llama_decode untuk semua sequence aktif.
        if (!session.context->decode_multi_seq(batch_items)) {
            for (auto& s : active) {
                finalize_slot(std::move(s), OperationStatus::ErrorInternal,
                              "llama_decode multi-sequence gagal");
            }
            active.clear();
            break;
        }

        // D. Sampling & evaluasi terminasi per slot.
        std::vector<std::unique_ptr<ActiveSlot>> survivors;
        survivors.reserve(active.size());

        for (auto& s : active) {
            if (is_aborted(*s)) {
                s->result.finish_reason = FinishReason::Cancelled;
                finalize_slot(std::move(s), OperationStatus::Success, "");
                continue;
            }
            if (s->batch_logit_idx < 0) {
                survivors.push_back(std::move(s));
                continue;
            }
            if (s->req->max_tokens == 0) {
                s->result.finish_reason = FinishReason::Length;
                finalize_slot(std::move(s), OperationStatus::Success, "");
                continue;
            }

            const int32_t token = s->sampler->sample(session.context->raw_ctx(), s->batch_logit_idx);
            if (token < 0) {
                finalize_slot(std::move(s), OperationStatus::ErrorInternal, "Sampler gagal");
                continue;
            }
            if (tok.is_eog(token)) {
                s->result.finish_reason = FinishReason::EOG;
                finalize_slot(std::move(s), OperationStatus::Success, "");
                continue;
            }

            if (!s->first_token_recorded) {
                s->first_token_time = Clock::now();
                s->first_token_recorded = true;
            }

            const int32_t max_rep = s->item_config.generation.max_token_repeat_streak;
            if (max_rep > 0) {
                if (token == s->last_token) {
                    if (++s->repeat_streak >= max_rep) {
                        s->result.finish_reason = FinishReason::EOG;
                        finalize_slot(std::move(s), OperationStatus::Success, "");
                        continue;
                    }
                } else {
                    s->last_token = token;
                    s->repeat_streak = 1;
                }
            }

            ++s->generated_count;
            s->result.generated_tokens.push_back(token);

            const std::string piece = tok.token_to_piece(token);
            if (s->process_piece(piece)) {
                finalize_slot(std::move(s), OperationStatus::Success, "");
                continue;
            }

            if (s->generated_count >= s->req->max_tokens) {
                s->result.finish_reason = FinishReason::Length;
                finalize_slot(std::move(s), OperationStatus::Success, "");
                continue;
            }
            if (static_cast<uint32_t>(s->pos) >= per_seq_ctx ||
                (unified && total_kv_used >= n_ctx)) {
                s->result.finish_reason = FinishReason::ContextLimit;
                finalize_slot(std::move(s), OperationStatus::Success, "");
                continue;
            }

            s->pending_token = token;
            survivors.push_back(std::move(s));
        }

        active = std::move(survivors);
    }

    // Item yang tertinggal di antrean (tidak pernah dapat slot) ditandai cancelled.
    while (!pending_queue.empty()) {
        auto s = std::move(pending_queue.front());
        pending_queue.pop();
        s->result.finish_reason = FinishReason::Cancelled;
        s->result.success = true;
        auto& dst = out_items[s->input_index];
        dst.input_index = s->input_index;
        dst.status = OperationStatus::Success;
        dst.generation = std::move(s->result);
    }

    session.context->clear_kv();
    session.kv_tokens.clear();
}

} // namespace simulacrum::engine
