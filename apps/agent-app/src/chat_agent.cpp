#include "agent/chat_agent.hpp"

#include "intent-injector/intent_definition.hpp"
#include "intent-injector/intent_recognizer.hpp"
#include "memory/memory_config.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::agent {

namespace fs = std::filesystem;

namespace {

int64_t now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

} // namespace

void ChatAgent::apply_persona_profile_locked() {
    if (!persona_ready_ || !assembler_) return;
    const PersonaProfile prof = persona_store_.load_profile();

    // Posisi 1 mengambil identity_line + hard_constraints + forbidden_phrases dari persona.sqlite
    if (!prof.identity_line.empty()) {
        assembler_->update_static_prompt(
            prof.identity_line, prof.hard_constraints, prof.forbidden_phrases);
        chat_llm_cfg_.system_prompt = assembler_->static_system_prompt();
    }

    emotion_sm_.configure(prof.to_emotion_policy(1800), &logger_);
}

void ChatAgent::apply_delayed_satisfaction_feedback(const ExternalFeedbackReport& report) {
    if (!persona_ready_ || !report.has_delayed_feedback) return;

    auto staged = persona_store_.peek_latest_staging();
    if (!staged) return;

    float delta_w = 0.0f;
    if (report.s_delayed >= 0.75f) {
        delta_w = (report.s_delayed - 0.65f) * 0.20f; // +0.02 .. +0.07
    } else if (report.s_delayed <= 0.45f) {
        delta_w = (report.s_delayed - 0.65f) * 0.25f; // -0.05 .. -0.16
    }

    for (const auto& ex_id : staged->used_exemplar_ids) {
        (void)persona_store_.adjust_exemplar_weight(ex_id, delta_w, report.s_delayed);
    }

    size_t pruned = 0;
    if (delta_w < 0.0f) {
        pruned = persona_store_.prune_weak_evolved(0.15f);
    }
    (void)persona_store_.clear_staging(staged->staging_id);

    if (logger_.enabled()) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "closed_loop turn=" << staged->turn_id
            << " s_delayed=" << std::fixed << std::setprecision(2) << report.s_delayed
            << " delta_w=" << std::showpos << delta_w << std::noshowpos
            << " updated=" << staged->used_exemplar_ids.size()
            << " pruned=" << pruned;
        logger_.log(LogTag::Persona, oss.str());
    }
}

ChatAgent::~ChatAgent() {
    shutdown();
}

void ChatAgent::set_memory_context_callback(std::function<void(const std::string&)> cb) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    memory_ui_cb_ = std::move(cb);
}

bool ChatAgent::initialize(const AgentConfig& cfg, std::string& error_out) {
    cfg_            = cfg;
    strip_thinking_ = cfg.strip_thinking;

    // 1. Inisialisasi Debug & Trace Logger paling awal agar semua tahap startup tercatat
    if (!logger_.configure(cfg_.debug)) {
        // Non-fatal: lanjutkan walau file log gagal dibuat
    }
    logger_.log(LogTag::System,
                "initialize start: llm=" + cfg_.llm_chat_config_path +
                " embedding=" + cfg_.embedding_config_path +
                " memory_cfg=" + cfg_.memory_config_path);

    try {
        // 2. Konfigurasi engine::Runtime tunggal (dipakai bersama chat, writer, & embedding)
        if (!cfg_.runtime_config_path.empty() && fs::is_regular_file(cfg_.runtime_config_path)) {
            runtime_.configure_engine(cfg_.runtime_config_path);
        } else {
            engine::EngineConfig default_engine;
            default_engine.execution_mode              = engine::ExecutionMode::PerSession;
            default_engine.load_strategy               = engine::LoadStrategy::Lazy;
            default_engine.session.max_active_sessions = 3;
            runtime_.configure_engine(default_engine);
        }

        // 3. Muat konfigurasi LLM Chat Utama (Posisi 1 disusun oleh ContextAssembler)
        if (cfg_.llm_chat_config_path.empty() || !fs::is_regular_file(cfg_.llm_chat_config_path)) {
            error_out = "File konfigurasi LLM (--llm) tidak ditemukan: " + cfg_.llm_chat_config_path;
            logger_.log(LogTag::Error, error_out);
            return false;
        }
        chat_llm_cfg_ = engine::load_llm_config(cfg_.llm_chat_config_path);
        if (!fs::is_regular_file(chat_llm_cfg_.model.path)) {
            error_out = "File model GGUF tidak ditemukan: " + chat_llm_cfg_.model.path;
            logger_.log(LogTag::Error, error_out);
            return false;
        }

        model_name_        = fs::path(chat_llm_cfg_.model.path).filename().string();
        chat_session_id_   = !cfg_.chat_session_id.empty()
                                 ? cfg_.chat_session_id
                                 : (!chat_llm_cfg_.session_id.empty() ? chat_llm_cfg_.session_id : "lam-chat");
        writer_session_id_ = !cfg_.writer_session_id.empty() ? cfg_.writer_session_id : "lam-writer";

        // 4. ContextAssembler (Posisi 1 Prefix Statis + Posisi 2 Working Memory)
        const std::string base_identity = !chat_llm_cfg_.system_prompt.empty()
                                              ? chat_llm_cfg_.system_prompt
                                              : cfg_.agent_identity_prompt;
        assembler_ = std::make_unique<ContextAssembler>(cfg_.budget, base_identity, &logger_);
        chat_llm_cfg_.system_prompt = assembler_->static_system_prompt();
        chat_llm_cfg_.session_id    = chat_session_id_;

        // 5. Muat konfigurasi LLM Writer (opsional: fallback salinan chat_llm_cfg_ mode deterministik)
        if (!cfg_.llm_writer_config_path.empty() && fs::is_regular_file(cfg_.llm_writer_config_path)) {
            writer_llm_cfg_ = engine::load_llm_config(cfg_.llm_writer_config_path);
        } else {
            writer_llm_cfg_                     = chat_llm_cfg_;
            writer_llm_cfg_.thinking_mode       = "disabled";
            writer_llm_cfg_.reasoning_format    = "none";
            writer_llm_cfg_.sampler.temperature = 0.1f;
            writer_llm_cfg_.persistent_cache    = false;
        }
        writer_llm_cfg_.session_id = writer_session_id_;

        // 6. Subsistem Embedding + MemoryStore + TurnStreamStore + IntentBridge (graceful fallback!)
        memory::MemoryConfig mem_cfg;
        if (!cfg_.memory_config_path.empty() && fs::is_regular_file(cfg_.memory_config_path)) {
            mem_cfg = memory::load_memory_config(cfg_.memory_config_path);
        } else {
            mem_cfg.storage_dir        = "data/lam/memory";
            mem_cfg.fingerprint_policy = memory::FingerprintMismatchPolicy::AutoRebuild;
        }
        if (!cfg_.memory_storage_dir_override.empty()) {
            mem_cfg.storage_dir = cfg_.memory_storage_dir_override;
        }
        const std::string abs_mem_dir = fs::absolute(fs::path(mem_cfg.storage_dir)).string();
        mem_cfg.storage_dir = abs_mem_dir;

        // Buka TurnStreamStore (antrean persisten + FocusState)
        std::string ts_err;
        if (!turn_stream_.open((fs::path(abs_mem_dir) / "turn_stream.sqlite").string(), ts_err)) {
            logger_.log(LogTag::Error, "TurnStreamStore gagal dibuka: " + ts_err);
        } else {
            focus_.configure(cfg_.recall, &logger_);
            focus_.restore(turn_stream_.load_focus_state());
            // Pulihkan potongan Working Memory terbaru dari arus berkelanjutan
            auto recent = turn_stream_.get_recent_turns(cfg_.budget.sliding_block_turns * 2);
            assembler_->restore_working_memory(recent);
            logger_.log(LogTag::System,
                        "turn_stream restored: working_msgs=" + std::to_string(recent.size()) +
                        " unconsolidated=" + std::to_string(turn_stream_.unconsolidated_count()) +
                        " warm_topic=" + (focus_.state().has_warm_topic() ? focus_.state().warm_topic_id : "none"));
        }

        // Inisialisasi Embedding & MemoryStore jika embedding.json tersedia
        const bool has_embed_cfg = !cfg_.embedding_config_path.empty() &&
                                   fs::is_regular_file(cfg_.embedding_config_path);
        if (has_embed_cfg) {
            memory_embedder_ = std::make_shared<memory::RuntimeEmbeddingAdapter>(runtime_);
            if (memory_embedder_->initialize(cfg_.embedding_config_path)) {
                auto mr = memory_store_.open(mem_cfg, memory_embedder_);
                if (mr.ok()) {
                    memory_ready_ = true;
                    logger_.log(LogTag::System,
                                "MemoryStore ready: dir=" + abs_mem_dir +
                                " dim=" + std::to_string(memory_embedder_->dimension()) +
                                " records=" + std::to_string(memory_store_.stats().total_records) +
                                " edges=" + std::to_string(memory_store_.stats().total_graph_edges));
                } else {
                    logger_.log(LogTag::Error,
                                "MemoryStore gagal dibuka (" + std::string(memory::memory_status_name(mr.status)) +
                                "): " + mr.error_message);
                }

                // Inisialisasi IntentRecognizer jika file intents.lam.v5.json ada
                if (!cfg_.intent_config_path.empty() && fs::is_regular_file(cfg_.intent_config_path)) {
                    intent_embedder_ = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime_);
                    if (intent_embedder_->initialize(cfg_.embedding_config_path)) {
                        auto defs = std::make_shared<intent::IntentDefinitionSet>(
                            intent::load_definitions_from_json(cfg_.intent_config_path));
                        auto rec = std::make_shared<intent::IntentRecognizer>(intent_embedder_, defs);
                        const std::string proto_cache = (fs::path(abs_mem_dir) / "intent_proto.bin").string();
                        if (!rec->load_prototypes(proto_cache)) {
                            if (rec->build_prototypes()) {
                                (void)rec->save_prototypes(proto_cache);
                            }
                        }
                        if (rec->classifier().has_prototypes()) {
                            intent_bridge_.set_recognizer(rec);
                            intent_ready_ = true;
                            logger_.log(LogTag::System, "IntentRecognizer ready: " + cfg_.intent_config_path);
                        }
                    }
                }
            } else {
                logger_.log(LogTag::Error, "Gagal inisialisasi model embedding: " + cfg_.embedding_config_path);
            }
        } else {
            logger_.log(LogTag::System, "embedding.json tidak ditemukan -> berjalan dalam mode chat tanpa vector memory");
        }

        intent_bridge_.set_logger(&logger_);
        recaller_ = std::make_unique<RecallOrchestrator>(
            cfg_.recall, memory_ready_ ? &memory_store_ : nullptr, &focus_, &logger_);

        consolidator_ = std::make_unique<ConsolidationEngine>(
            cfg_.consolidation,
            memory_ready_ ? &memory_store_ : nullptr,
            turn_stream_.is_open() ? &turn_stream_ : nullptr,
            &logger_);
        consolidator_->attach_runtime(&runtime_, writer_llm_cfg_, writer_session_id_);

        // =====================================================================
        // 7. Subsistem Persona (aktif dengan embedding jika siap, atau fallback leksikal)
        // =====================================================================
        persona_db_path_ = (fs::path(abs_mem_dir) / "persona.sqlite").string();
        std::string ps_err;
        if (persona_store_.open(persona_db_path_, ps_err, &logger_)) {
            (void)persona_store_.ensure_default_profile();

            if (memory_embedder_ && memory_embedder_->ready()) {
                (void)persona_store_.backfill_embeddings(memory_embedder_.get());
            }

            persona_matcher_.configure(
                &persona_store_,
                (intent_embedder_ && intent_embedder_->ready()) ? intent_embedder_ : nullptr,
                (fs::path(abs_mem_dir) / "persona_proto.bin").string(),
                &logger_);
            (void)persona_matcher_.reload();

            FeedbackAnalyzerConfig facfg;
            facfg.idle_decay_sec      = 1800;
            facfg.quick_reply_max_sec = 10;
            feedback_analyzer_.configure(facfg, &persona_store_, &persona_matcher_, &logger_);

            greeting_mgr_.set_idle_gap_sec(1800);

            persona_ready_ = true;
            {
                std::lock_guard<std::mutex> lock(state_mtx_);
                apply_persona_profile_locked();
                emotion_sm_.restore(persona_store_.load_emotion_state(emotion_sm_.policy()));
                turn_counter_    = emotion_sm_.state().turn_counter;
                prev_turn_at_ms_ = emotion_sm_.state().last_updated_at_ms;
            }

            // Pulihkan pasangan user->assistant terakhir agar repeat/followup detector siap lintas restart
            if (turn_stream_.is_open()) {
                auto last2 = turn_stream_.get_recent_turns(2);
                if (last2.size() == 2 && last2[0].role == "user" && last2[1].role == "assistant") {
                    prev_user_text_      = last2[0].content;
                    prev_assistant_text_ = last2[1].content;
                }
            }

            const auto pst = persona_store_.stats();
            logger_.log(LogTag::Persona,
                        "PersonaStore ready: " + persona_db_path_ +
                        " mode=" + (persona_matcher_.using_embeddings() ? "embedding" : "lexical") +
                        " triggers=" + std::to_string(pst.total_triggers) +
                        " exemplars=" + std::to_string(pst.seed_exemplars + pst.evolved_exemplars) +
                        " emotion=" +
                        std::string(plutchik_specific_label(
                            emotion_sm_.state().emotion,
                            emotion_sm_.state().intensity)));
        } else {
            logger_.log(LogTag::Error, "PersonaStore gagal dibuka: " + ps_err);
        }

        last_activity_ms_.store(now_epoch_ms(), std::memory_order_release);
        initialized_ = true;

        if (memory_ready_ && cfg_.consolidation.enabled) {
            start_idle_monitor();
        }

        logger_.log(LogTag::System,
                    "initialize complete: model=" + model_name_ +
                    " memory=" + (memory_ready_ ? "on" : "off") +
                    " intent=" + (intent_ready_ ? "on" : "heuristic") +
                    " persona=" + (persona_ready_ ? "on" : "off"));
        return true;
    } catch (const std::exception& e) {
        error_out = e.what();
        logger_.log(LogTag::Error, "initialize exception: " + error_out);
        return false;
    }
}

std::string ChatAgent::send_turn(const std::string& user_input,
                                 ui::InferenceStats& out_stats,
                                 const ui::GenerationCallbacks& cb) {
    if (!initialized_) {
        throw std::runtime_error("ChatAgent belum diinisialisasi.");
    }

    struct ChatTurnGuard {
        std::atomic<bool>& flag;
        std::atomic<int64_t>& ts;
        ChatTurnGuard(std::atomic<bool>& f, std::atomic<int64_t>& t) : flag(f), ts(t) {
            flag.store(true, std::memory_order_release);
            ts.store(now_epoch_ms(), std::memory_order_release);
        }
        ~ChatTurnGuard() {
            ts.store(now_epoch_ms(), std::memory_order_release);
            flag.store(false, std::memory_order_release);
        }
    } turn_guard(in_chat_turn_, last_activity_ms_);

    // 0. Prioritas Utama Chat: hentikan background consolidation jika sedang berjalan
    if (consolidator_ && consolidator_->is_running()) {
        if (cb.on_log) cb.on_log("Menjeda konsolidasi latar belakang...");
        consolidator_->preempt_for_chat();
    }

    const int64_t now = now_epoch_ms();

    // 1. Sensor Intent (Non-LLM)
    if (cb.on_log) cb.on_log("[INTENT] Menganalisis pesan...");
    intent::SystemState rstate;
    rstate.set("turn_count", static_cast<int>(turn_count()));
    rstate.set("has_warm_topic", focus_.state().has_warm_topic());
    const AgentTurnSignals signals = intent_bridge_.analyze(user_input, rstate);

    logger_.log(LogTag::UserInput,
                "priority=" + std::string(signals.priority_remember ? "true" : "false") +
                " text=\"" + user_input + "\"");

    // 2. Read Path 2-Lapis (100% Non-LLM)
    RecallBundle recall_bundle;
    if (memory_ready_ && recaller_) {
        if (cb.on_log) cb.on_log("[MEMORY] Menelusuri memori aktif & asosiasi...");
        recall_bundle = recaller_->recall(user_input, signals, now);
        if (turn_stream_.is_open()) {
            (void)turn_stream_.save_focus_state(focus_.state());
        }
        if (!recall_bundle.ui_summary.empty()) {
            std::function<void(const std::string&)> ui_cb;
            {
                std::lock_guard<std::mutex> lock(state_mtx_);
                ui_cb = memory_ui_cb_;
            }
            if (ui_cb) ui_cb(recall_bundle.ui_summary);
        }
    }

    // =========================================================================
    // 2.5 PERSONA: Feedback (Lapis A+B) -> Closed-Loop S_delayed -> Emosi -> Exemplar
    // =========================================================================
    std::string extra_pos3;
    std::string resolved_intent_tag = "casual";
    PlutchikEmotion active_emotion   = PlutchikEmotion::Neutral;
    EmotionIntensity active_intensity = EmotionIntensity::Low;
    std::vector<std::string> used_exemplar_ids;

    if (persona_ready_) {
        FeedbackAnalysisInput fin;
        std::string warm_label;
        std::string startup_note;
        int64_t cur_turn = 0;
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            fin.user_input               = user_input;
            fin.prev_user_text           = prev_user_text_;
            fin.prev_user_embedding      = prev_user_embedding_;
            fin.prev_assistant_text      = prev_assistant_text_;
            fin.prev_assistant_embedding = prev_assistant_embedding_;
            fin.prev_turn_at_ms          = prev_turn_at_ms_;
            fin.now_ms                   = now;
            cur_turn                     = turn_counter_;
            warm_label                   = focus_.state().warm_topic_label;
            startup_note                 = pending_startup_greeting_note_;
        }

        const auto gctx = greeting_mgr_.build_context(
            static_cast<size_t>(std::max<int64_t>(0, cur_turn)),
            fin.prev_turn_at_ms, now, warm_label);
        fin.context_flag = gctx.arrival_flag;

        memory::MemoryEmbeddingAdapter* active_emb =
            (memory_embedder_ && memory_embedder_->ready()) ? memory_embedder_.get() : nullptr;

        const auto report = feedback_analyzer_.analyze(fin, active_emb);

        // Evaluasi & perbarui bobot exemplar dari giliran sebelumnya via S_delayed
        apply_delayed_satisfaction_feedback(report);

        EmotionTransitionResult tr;
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            tr = emotion_sm_.step(report.emotion_input);
        }
        (void)persona_store_.save_emotion_state(tr.current);

        ExemplarQuery eq;
        eq.intent_tag       = report.resolved_intent_tag;
        eq.emotion          = tr.current.emotion;
        eq.intensity        = tr.current.intensity;
        eq.blocked_emotions = tr.blocked_emotions;
        eq.user_input       = user_input;
        eq.current_turn     = cur_turn + 1;
        eq.max_count        = static_cast<size_t>(std::max(1, persona_store_.load_profile().max_exemplars));
        auto chosen_exemplars = persona_store_.select_exemplars(eq, active_emb);

        used_exemplar_ids.reserve(chosen_exemplars.size());
        for (const auto& ex : chosen_exemplars) used_exemplar_ids.push_back(ex.exemplar.id);
        (void)persona_store_.mark_exemplars_used(used_exemplar_ids, cur_turn + 1);

        resolved_intent_tag = report.resolved_intent_tag;
        active_emotion      = tr.current.emotion;
        active_intensity    = tr.current.intensity;

        if (!startup_note.empty()) extra_pos3 += startup_note + "\n";
        extra_pos3 += render_persona_position3_block(report, gctx, tr, chosen_exemplars);

        if (cb.on_log) {
            cb.on_log("[PERSONA] " +
                      std::string(plutchik_specific_label(tr.current.emotion, tr.current.intensity)) +
                      " intent=" + report.resolved_intent_tag +
                      " exemplars=" + std::to_string(chosen_exemplars.size()));
        }
    }

    // 3. Context Assembly (4 Posisi Satu Konteks, Posisi 3 Ephemeral berisi Persona + Memory)
    if (cb.on_log) cb.on_log("[CONTEXT] Menyusun konteks 4 posisi...");
    AssembledContext ctx;
    bool strip_think = true;
    engine::LlmConfig llm_cfg_snapshot;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        strip_think      = strip_thinking_;
        llm_cfg_snapshot = chat_llm_cfg_;
        ctx = assembler_->assemble(
            user_input,
            recall_bundle,
            memory_ready_ ? &memory_store_ : nullptr,
            focus_.state().warm_topic_label,
            extra_pos3);
    }

    if (logger_.enabled() && logger_.config().log_full_prompt) {
        std::ostringstream pdetail;
        pdetail << "session=" << chat_session_id_ << " msgs=" << ctx.messages.size() << "\n";
        for (size_t i = 0; i < ctx.messages.size(); ++i) {
            pdetail << "[" << i << "] " << ctx.messages[i].role << ": " << ctx.messages[i].content << "\n";
        }
        logger_.log(LogTag::LlmChat, "request_prompt", pdetail.str());
    }

    // 4. Satu Kali Panggilan LLM Chat Utama (Streaming + KV Reuse)
    engine::GenerationRequest req;
    req.session_id      = chat_session_id_;
    req.messages        = std::move(ctx.messages);
    req.max_tokens      = cfg_.budget.max_response_tokens;
    req.strip_thinking  = strip_think;
    req.on_token        = cb.on_token;
    req.on_reasoning    = cb.on_reasoning;
    req.on_prompt_ready = cb.on_prompt_ready;
    req.abort_signal    = cb.abort_signal;

    // Multi-turn KV reuse penuh: Posisi 1 + Posisi 2 yang bersih otomatis di-reuse sebagai common prefix!
    req.reset_generate = false;
    req.anchor_turn    = 0;

    if (cb.on_log) cb.on_log("[LLM] Menjalankan inferensi...");
    auto res = runtime_.generate(llm_cfg_snapshot, req, /*stream=*/true, /*collect_metrics=*/true);

    if (!res.ok()) {
        const std::string err_msg =
            std::string(engine::operation_status_name(res.status)) + ": " + res.error_message;
        logger_.log(LogTag::Error, "LLM generate gagal: " + err_msg);
        throw std::runtime_error(err_msg);
    }

    const auto& m = res.value.metrics;
    out_stats.prompt_tokens         = static_cast<size_t>(m.prompt_tokens);
    out_stats.decode_time_ms        = m.prompt_time_ms;
    out_stats.decode_tps            = m.prefill_tps;
    out_stats.cache_hit             = m.cache_hit;
    out_stats.reused_tokens         = m.reused_tokens;
    out_stats.reuse_time_ms         = m.reuse_time_ms;
    out_stats.reuse_tps             = m.reuse_tps;
    out_stats.gen_tokens            = static_cast<size_t>(m.gen_tokens);
    out_stats.gen_time_ms           = m.gen_time_ms;
    out_stats.gen_tps               = m.generation_tps;
    out_stats.total_time_ms         = m.total_time_ms;
    out_stats.context_size          = m.context_size;
    out_stats.context_usage_percent = m.context_usage_percent;

    if (logger_.enabled()) {
        std::ostringstream lsum;
        lsum.imbue(std::locale::classic());
        lsum << "session=" << chat_session_id_
             << " finish=" << engine::finish_reason_name(res.value.finish_reason)
             << " prompt=" << m.prompt_tokens << "(reused=" << m.reused_tokens << ")"
             << " gen=" << m.gen_tokens
             << " ttft=" << std::fixed << std::setprecision(1) << m.ttft_ms << "ms"
             << " tps=" << m.generation_tps
             << " ctx=" << m.context_usage_percent << "%";

        std::ostringstream ldet;
        if (logger_.config().log_llm_reasoning && !res.value.reasoning_text.empty()) {
            ldet << "--- REASONING ---\n" << res.value.reasoning_text << "\n";
        }
        ldet << "--- RESPONSE ---\n" << res.value.text;
        logger_.log(LogTag::LlmChat, lsum.str(), ldet.str());
    }

    // 5. Post-Turn (Tanpa LLM): simpan HANYA giliran bersih (tanpa Posisi 3!) ke Working Memory & TurnStream
    const bool cancelled_empty =
        (res.value.finish_reason == engine::FinishReason::Cancelled) && res.value.text.empty();

    if (!cancelled_empty) {
        const int64_t end_ts = now_epoch_ms();
        const int64_t u_tid = turn_stream_.is_open()
                                  ? turn_stream_.append_turn("user", user_input, signals.priority_remember, now)
                                  : 0;
        const int64_t a_tid = turn_stream_.is_open()
                                  ? turn_stream_.append_turn("assistant", res.value.text, false, end_ts)
                                  : 0;

        bool pressure_triggered = false;
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            assembler_->append_clean_turn({u_tid, "user", user_input, 0, signals.priority_remember});
            assembler_->append_clean_turn({a_tid, "assistant", res.value.text, 0, false});
            pressure_triggered = assembler_->needs_consolidation_pressure();
        }

        // Jika Working Memory mendekati soft budget, picu Rolling Consolidation asinkron!
        if (pressure_triggered && memory_ready_ && cfg_.consolidation.enabled && consolidator_) {
            (void)consolidator_->trigger_async("pressure");
        }
    } else {
        runtime_.reset_session(chat_session_id_);
    }

    // 6. Update state persona & dorong ke staging untuk evaluasi S_delayed di giliran berikutnya
    if (persona_ready_ && !cancelled_empty) {
        const int64_t done_ms = now_epoch_ms();
        std::vector<float> u_emb, a_emb;
        if (memory_embedder_ && memory_embedder_->ready()) {
            u_emb = memory_embedder_->embed(user_input);
            if (!res.value.text.empty()) {
                a_emb = memory_embedder_->embed(res.value.text);
            }
        }

        int64_t next_turn_num = 0;
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            prev_user_text_           = user_input;
            prev_assistant_text_      = res.value.text;
            prev_user_embedding_      = std::move(u_emb);
            prev_assistant_embedding_ = std::move(a_emb);
            prev_turn_at_ms_          = done_ms;
            turn_counter_            += 1;
            next_turn_num             = turn_counter_;
            pending_startup_greeting_note_.clear();
        }

        PersonaStagingEntry stage;
        stage.turn_id           = next_turn_num;
        stage.intent_tag        = resolved_intent_tag;
        stage.emotion           = active_emotion;
        stage.intensity         = active_intensity;
        stage.cue_text          = user_input;
        stage.reply_text        = res.value.text;
        stage.used_exemplar_ids = used_exemplar_ids;
        stage.s_instant         = 0.0f;
        stage.created_at        = done_ms;
        (void)persona_store_.push_staging(stage);
    }

    return res.value.text;
}

std::string ChatAgent::remember_now(const std::string& text) {
    if (text.empty()) return "Gunakan: /remember <informasi yang ingin diingat>";
    const int64_t now = now_epoch_ms();

    if (turn_stream_.is_open()) {
        (void)turn_stream_.append_turn("user", "[!INGAT] " + text, true, now);
    }

    if (!memory_ready_) {
        return "Tercatat di antrean [!INGAT] (MemoryStore belum aktif karena embedding.json belum tersedia).";
    }

    const auto& fs = focus_.state();
    const std::string topic_id    = fs.has_warm_topic() ? fs.warm_topic_id : "T-UMUM-CATATAN";
    const std::string topic_label = fs.has_warm_topic() ? fs.warm_topic_label : "Umum/Catatan";
    const std::string domain      = fs.has_warm_topic() ? fs.warm_domain : "Umum";

    auto r = memory_store_.add("atomic.fact", {
        {"epistemic", "user_fact"},
        {"metadata", {
            {"scope",           fs.has_warm_topic() ? "topic" : "global"},
            {"domain",          domain},
            {"topic_id",        topic_id},
            {"priority_marked", true}
        }},
        {"llm_content", {
            {"topic_label", topic_label},
            {"text",        text}
        }}
    });

    if (!r.ok()) {
        logger_.log(LogTag::Error, "/remember gagal: " + r.error_message);
        return "Gagal menyimpan memori: " + r.error_message;
    }

    (void)memory_store_.flush();
    logger_.log(LogTag::System, "/remember saved id=" + r.value.system.memory_id + " text=\"" + text + "\"");
    return "Disimpan sebagai Fakta User [" + r.value.system.memory_id + "] (" + topic_label + ").";
}

std::string ChatAgent::consolidate_now() {
    if (!memory_ready_ || !consolidator_) {
        return "Konsolidasi tidak tersedia (MemoryStore belum aktif).";
    }
    consolidator_->preempt_for_chat();
    auto sum = consolidator_->run_once("manual");
    if (!sum.error_message.empty()) {
        return "Konsolidasi gagal: " + sum.error_message;
    }
    if (sum.consolidated_up_to_turn > 0) {
        std::lock_guard<std::mutex> lock(state_mtx_);
        if (assembler_->working_turn_count() > cfg_.budget.sliding_block_turns) {
            assembler_->drop_turns_up_to(sum.consolidated_up_to_turn);
        }
    }
    std::ostringstream oss;
    oss << "Konsolidasi selesai (s.d. turn #" << sum.consolidated_up_to_turn << "): "
        << sum.episodes_created << " episode, +" << sum.atomics_added << " add, "
        << sum.atomics_reinforced << " reinforce, "
        << sum.atomics_superseded << " supersede, "
        << sum.atomics_contradicted << " contradict"
        << (sum.priority_fallbacks > 0 ? (", " + std::to_string(sum.priority_fallbacks) + " fallback [!INGAT]") : "");
    return oss.str();
}

std::string ChatAgent::memory_summary() const {
    std::ostringstream oss;
    if (!memory_ready_) {
        oss << "MemoryStore : NONAKTIF (embedding.json tidak tersedia)\n";
    } else {
        const auto st = memory_store_.stats();
        oss << "MemoryStore : AKTIF (" << (st.read_only_mode ? "READ-ONLY" : "RW") << ")\n"
            << "Total Data  : " << st.total_records
            << " (aktif=" << st.active_surface_count
            << ", episode=" << st.active_deep_count
            << ", superseded=" << st.superseded_count
            << ", archived=" << st.archived_count << ")\n"
            << "Graf H-CSR  : " << st.total_graph_edges << " edges / " << st.total_csr_chunks << " chunks\n"
            << "Search RAM  : " << (st.search_index_ram_bytes / 1024) << " KB\n";
    }
    const auto& fs = focus_.state();
    oss << "Topik Hangat: " << (fs.has_warm_topic() ? (fs.warm_topic_id + " (" + fs.warm_topic_label + ")") : "Netral (Global)") << "\n"
        << "Antrean Tulis: " << (turn_stream_.is_open() ? turn_stream_.unconsolidated_count() : 0) << " pesan belum terkonsolidasi"
        << (consolidator_ && consolidator_->is_running() ? " [sedang berjalan]" : "");
    return oss.str();
}

std::string ChatAgent::recent_trace(size_t n) const {
    auto lines = logger_.recent_entries(n);
    if (lines.empty()) {
        return logger_.enabled()
                   ? "Belum ada entri trace. (Log file: " + logger_.config().log_file + ")"
                   : "Debug trace nonaktif. Aktifkan dengan /debug atau --debug.";
    }
    std::ostringstream oss;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) oss << "\n";
        oss << lines[i];
    }
    return oss.str();
}

bool ChatAgent::toggle_debug() {
    const bool next = !logger_.enabled();
    logger_.set_enabled(next);
    if (next) logger_.log(LogTag::System, "debug trace enabled via /debug");
    return next;
}

void ChatAgent::reset() {
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        if (assembler_) assembler_->clear_working_memory();
    }
    if (initialized_) {
        runtime_.reset_session(chat_session_id_);
        logger_.log(LogTag::System, "/clear: Working Memory & KV cache chat dibersihkan (MemoryStore tetap utuh)");
    }
}

std::string ChatAgent::render_persona_position3_block(
        const ExternalFeedbackReport& report,
        const GreetingContext& gctx,
        const EmotionTransitionResult& tr,
        const std::vector<SelectedExemplar>& exemplars) const {
    if (!persona_ready_) return "";
    std::ostringstream oss;
    oss.imbue(std::locale::classic());

    if (report.is_greeting) {
        oss << GreetingManager::render_turn_greeting_context(gctx) << "\n";
    }

    const std::string label = plutchik_specific_label(tr.current.emotion, tr.current.intensity);
    oss << "[PERSONA: " << label
        << " | v=" << std::fixed << std::setprecision(2) << tr.current.valence
        << " a=" << tr.current.arousal << "]";
    if (report.is_greeting)        oss << " [sapaan]";
    if (report.is_friction)        oss << " [friksi]";
    if (report.is_repeat_question) oss << " [pertanyaan berulang]";
    oss << "\n";

    if (!exemplars.empty()) {
        oss << "[CONTOH GAYA]\n";
        for (const auto& ex : exemplars) {
            oss << "  User: " << ex.exemplar.cue_text
                << " -> Assistant: " << ex.exemplar.reply_text << "\n";
        }
    }
    return oss.str();
}

std::string ChatAgent::render_startup_persona_block(
        const StartupGreetingPlan& plan,
        const EmotionTransitionResult& tr,
        const std::vector<SelectedExemplar>& exemplars) const {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << plan.situation_block << "\n";
    oss << "[PERSONA: " << plutchik_specific_label(tr.current.emotion, tr.current.intensity)
        << " | v=" << std::fixed << std::setprecision(2) << tr.current.valence
        << " a=" << tr.current.arousal << "] [startup]\n";
    if (!exemplars.empty()) {
        oss << "[CONTOH GAYA]\n";
        for (const auto& ex : exemplars) {
            oss << "  User: " << ex.exemplar.cue_text
                << " -> Assistant: " << ex.exemplar.reply_text << "\n";
        }
    }
    return oss.str();
}

std::string ChatAgent::generate_startup_greeting() {
    if (!initialized_ || !persona_ready_ || !cfg_.enable_startup_greeting) return "";

    const int64_t now = now_epoch_ms();
    int64_t past_turns = 0;
    int64_t last_ts    = 0;
    std::string warm_label;
    engine::LlmConfig llm_cfg_snapshot;
    bool strip_think = true;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        past_turns       = turn_counter_;
        last_ts          = prev_turn_at_ms_;
        warm_label       = focus_.state().warm_topic_label;
        llm_cfg_snapshot = chat_llm_cfg_;
        strip_think      = strip_thinking_;
    }

    const auto gctx = greeting_mgr_.build_context(
        static_cast<size_t>(std::max<int64_t>(0, past_turns)),
        last_ts, now, warm_label);
    const auto plan = greeting_mgr_.build_startup_plan(&persona_store_, gctx, now);

    EmotionTransitionResult tr;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        tr = emotion_sm_.step(plan.emotion_input);
    }
    (void)persona_store_.save_emotion_state(tr.current);

    ExemplarQuery eq;
    eq.intent_tag       = plan.intent_tag;
    eq.emotion          = tr.current.emotion;
    eq.intensity        = tr.current.intensity;
    eq.blocked_emotions = tr.blocked_emotions;
    eq.current_turn     = past_turns + 1;
    eq.max_count        = static_cast<size_t>(std::max(1, persona_store_.load_profile().max_exemplars));

    memory::MemoryEmbeddingAdapter* active_emb =
        (memory_embedder_ && memory_embedder_->ready()) ? memory_embedder_.get() : nullptr;
    auto exemplars = persona_store_.select_exemplars(eq, active_emb);

    const std::string pos3 = render_startup_persona_block(plan, tr, exemplars);

    engine::GenerationRequest req;
    req.session_id     = chat_session_id_;
    engine::GenerationRequest::ChatMessage cue;
    cue.role    = "user";
    cue.content = pos3 + "\n" + plan.internal_cue_text;
    req.messages.push_back(std::move(cue));
    req.max_tokens     = std::min(128, cfg_.budget.max_response_tokens);
    req.strip_thinking = strip_think;
    // anchor_turn=1: Posisi 1 tetap di-cache KV, cue internal startup dibersihkan pada turn user #1
    req.reset_generate = true;
    req.anchor_turn    = 1;

    auto res = runtime_.generate(llm_cfg_snapshot, req, /*stream=*/false, /*collect_metrics=*/false);
    if (!res.ok() || res.value.text.empty()) {
        logger_.log(LogTag::Persona, "startup_greeting skipped/failed: " + res.error_message);
        return "";
    }

    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        pending_startup_greeting_note_ = GreetingManager::render_previous_startup_note(res.value.text);
    }
    logger_.log(LogTag::Persona, "startup_greeting generated", res.value.text);
    return res.value.text;
}

std::string ChatAgent::persona_summary() const {
    if (!persona_ready_) {
        return "Persona : NONAKTIF (persona.sqlite tidak terbuka)";
    }
    const PersonaProfile prof = persona_store_.load_profile();
    const PersonaStoreStats st = persona_store_.stats();
    EmotionState es;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        es = emotion_sm_.state();
    }

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "Persona     : " << prof.name << " (" << prof.persona_id << ", lang=" << prof.language << ")\n"
        << "Emosi Aktif : " << plutchik_specific_label(es.emotion, es.intensity)
        << " (" << plutchik_emotion_name(es.emotion) << "/" << emotion_intensity_name(es.intensity)
        << ", v=" << std::fixed << std::setprecision(2) << es.valence
        << ", a=" << es.arousal
        << ", high_cd=" << es.high_cooldown_remaining << ")\n"
        << "Baseline    : " << plutchik_emotion_name(prof.baseline_emotion)
        << "/" << emotion_intensity_name(prof.baseline_intensity)
        << " (inertia=" << prof.inertia_weight << ", max_ex=" << prof.max_exemplars << ")\n"
        << "Matcher     : " << (persona_matcher_.using_embeddings() ? "embedding" : "lexical")
        << " (triggers=" << st.total_triggers
        << ": intent=" << st.intent_triggers
        << ", react=" << st.reaction_triggers
        << ", sys=" << st.system_triggers << ")\n"
        << "Exemplars   : seed=" << st.seed_exemplars
        << ", evolved=" << st.evolved_exemplars
        << ", embedded=" << st.embedded_exemplars
        << " | staging=" << st.staging_count << "\n"
        << "DB Path     : " << persona_db_path_;
    return oss.str();
}

std::string ChatAgent::reload_persona() {
    if (!persona_ready_) return "Persona tidak aktif.";
    if (in_chat_turn_.load(std::memory_order_acquire)) {
        return "Tunggu hingga generasi selesai sebelum /persona reload.";
    }

    size_t backfilled = 0;
    if (memory_embedder_ && memory_embedder_->ready()) {
        backfilled = persona_store_.backfill_embeddings(memory_embedder_.get());
    }
    (void)persona_matcher_.reload();

    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        apply_persona_profile_locked();
    }
    // Reset KV cache chat agar Posisi 1 (system_prompt baru) langsung terpakai
    runtime_.reset_session(chat_session_id_);

    const auto st = persona_store_.stats();
    logger_.log(LogTag::Persona,
                "reload_persona ok: backfilled=" + std::to_string(backfilled) +
                " triggers=" + std::to_string(st.total_triggers) +
                " exemplars=" + std::to_string(st.seed_exemplars + st.evolved_exemplars));

    return "Persona dimuat ulang (Posisi 1 diperbarui, backfill=" + std::to_string(backfilled) +
           ", triggers=" + std::to_string(st.total_triggers) +
           ", exemplars=" + std::to_string(st.seed_exemplars + st.evolved_exemplars) + ").";
}

std::string ChatAgent::reset_emotion() {
    if (!persona_ready_) return "Persona tidak aktif.";
    if (in_chat_turn_.load(std::memory_order_acquire)) {
        return "Tunggu hingga generasi selesai sebelum reset emosi.";
    }

    EmotionState st;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        emotion_sm_.reset_to_baseline(now_epoch_ms());
        st = emotion_sm_.state();
    }
    (void)persona_store_.save_emotion_state(st);
    return std::string("Emosi dikembalikan ke baseline: ") +
           plutchik_specific_label(st.emotion, st.intensity) + ".";
}

void ChatAgent::start_idle_monitor() {
    stop_monitor_.store(false, std::memory_order_release);
    monitor_thread_ = std::thread([this]() { idle_monitor_loop(); });
}

void ChatAgent::stop_idle_monitor() {
    stop_monitor_.store(true, std::memory_order_release);
    monitor_cv_.notify_all();
    if (monitor_thread_.joinable()) {
        monitor_thread_.join();
    }
}

void ChatAgent::idle_monitor_loop() {
    while (!stop_monitor_.load(std::memory_order_acquire)) {
        {
            std::unique_lock<std::mutex> lk(monitor_mtx_);
            monitor_cv_.wait_for(lk, std::chrono::seconds(2), [this]() {
                return stop_monitor_.load(std::memory_order_acquire);
            });
        }
        if (stop_monitor_.load(std::memory_order_acquire)) break;
        if (in_chat_turn_.load(std::memory_order_acquire)) continue;
        if (!memory_ready_ || !consolidator_ || consolidator_->is_running() || !turn_stream_.is_open()) {
            continue;
        }

        const size_t pending = turn_stream_.unconsolidated_count();
        if (pending < cfg_.consolidation.min_turns_for_consolidation) continue;

        const int64_t idle_ms = now_epoch_ms() - last_activity_ms_.load(std::memory_order_acquire);
        if (idle_ms >= cfg_.consolidation.idle_trigger_sec * 1000) {
            (void)consolidator_->trigger_async("idle");
        }
    }
}

void ChatAgent::shutdown() {
    if (!initialized_) return;
    stop_idle_monitor();
    if (consolidator_) consolidator_->shutdown();
    if (persona_ready_) {
        (void)persona_store_.save_emotion_state(emotion_sm_.state());
        persona_store_.close();
        persona_ready_ = false;
    }
    if (turn_stream_.is_open()) {
        (void)turn_stream_.save_focus_state(focus_.state());
        turn_stream_.close();
    }
    if (memory_ready_) {
        (void)memory_store_.flush();
        memory_store_.close();
        memory_ready_ = false;
    }
    runtime_.shutdown();
    logger_.log(LogTag::System, "shutdown complete");
    logger_.close();
    initialized_ = false;
}

void ChatAgent::set_strip_thinking(bool v) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    strip_thinking_ = v;
}

bool ChatAgent::strip_thinking() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return strip_thinking_;
}

size_t ChatAgent::turn_count() const {
    std::lock_guard<std::mutex> lock(state_mtx_);
    return assembler_ ? (assembler_->working_turn_count() / 2) : 0;
}

std::string ChatAgent::info_summary() const {
    std::ostringstream oss;
    oss << "Model      : " << model_name_ << "\n"
        << "Sessions   : chat=" << chat_session_id_ << ", writer=" << writer_session_id_ << "\n"
        << "Context    : " << chat_llm_cfg_.context.n_ctx << " hard / "
        << cfg_.budget.soft_budget_tokens << " soft\n"
        << "Max Tokens : " << cfg_.budget.max_response_tokens << "\n"
        << "Thinking   : " << chat_llm_cfg_.thinking_mode
        << " (strip=" << (strip_thinking() ? "on" : "off") << ")\n"
        << "Memory     : " << (memory_ready_ ? "aktif" : "nonaktif")
        << " | Intent: " << (intent_ready_ ? "embedding" : "heuristik") << "\n";
    if (persona_ready_) {
        const auto& es = emotion_sm_.state();
        oss << "Persona    : aktif (emosi="
            << plutchik_specific_label(es.emotion, es.intensity) << ")\n";
    } else {
        oss << "Persona    : nonaktif\n";
    }
    oss << "Debug Log  : " << (logger_.enabled() ? logger_.config().log_file : "off") << "\n"
        << "Working    : " << turn_count() << " pasang giliran";
    return oss.str();
}

} // namespace simulacrum::agent