#include "agent/pipeline/cached_embedding_adapter.hpp"
#include "agent/pipeline/work_reference.hpp"
#include "agent/app/chat_agent.hpp"

#include "intent-recognizer/intent_definition.hpp"
#include "intent-recognizer/intent_recognizer.hpp"
#include "memory/memory_config.hpp"
#include "persona/persona_prompt_formatter.hpp"

#include <algorithm>
#include <cctype>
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

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// Bridge MemoryStore -> ExperienceMemoryProvider untuk DifficultyEstimator
class MemoryExperienceBridge final : public cognitive::ExperienceMemoryProvider {
public:
    explicit MemoryExperienceBridge(memory::MemoryStore* store) : store_(store) {}

    std::vector<cognitive::MemoryExperienceHint> query_experience(
            const std::string& query_text,
            const std::string&,
            size_t top_k) const override {
        std::vector<cognitive::MemoryExperienceHint> out;
        if (!store_ || !store_->is_open() || store_->is_read_only() || query_text.empty()) {
            return out;
        }
        memory::MemorySearchQuery q;
        q.top_k     = top_k;
        q.min_score = 0.40f;
        auto sr = store_->search(query_text, q);
        if (!sr) return out;

        for (const auto& h : sr.value.hits) {
            cognitive::MemoryExperienceHint hint;
            hint.kind         = h.record.system.storage_group;
            hint.similarity   = h.score;
            hint.has_conflict = h.record.system.has_conflict;
            if (h.record.llm_content.contains("text") && h.record.llm_content["text"].is_string()) {
                const std::string low = ascii_lower(h.record.llm_content["text"].get<std::string>());
                if (low.find("cabang") != std::string::npos ||
                    low.find("sub-goal") != std::string::npos ||
                    low.find("decompose") != std::string::npos) {
                    hint.mentions_branch = true;
                }
            }
            out.push_back(std::move(hint));
        }
        return out;
    }

private:
    memory::MemoryStore* store_ = nullptr;
};

bool looks_like_passive_comment(const std::string& lower) {
    static const std::vector<std::string> cues = {
        "hmm", "hmmm", "yaudah", "ya sudah", "ok", "oke", "okey", "sip", "oh", "ohh", "..."
    };
    std::string clean = trim_ws(lower);
    while (!clean.empty() && (clean.back() == '.' || clean.back() == '!')) clean.pop_back();
    return std::find(cues.begin(), cues.end(), clean) != cues.end();
}



} // namespace

ChatAgent::~ChatAgent() {
    shutdown();
}

void ChatAgent::set_memory_context_callback(std::function<void(const std::string&)> cb) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    memory_ui_cb_ = std::move(cb);
}

void ChatAgent::apply_persona_profile_locked() {
    if (!persona_engine_.is_open() || !assembler_) return;
    const auto prof = persona_engine_.profile();
    if (!prof.identity_line.empty()) {
        assembler_->update_static_prompt(
            prof.identity_line, prof.hard_constraints, prof.forbidden_phrases);
        chat_llm_cfg_.system_prompt = assembler_->static_system_prompt();
    }
}

bool ChatAgent::init_runtime_and_llm(std::string& error_out) {
    if (!cfg_.runtime_config_path.empty() && fs::is_regular_file(cfg_.runtime_config_path)) {
        runtime_.configure_engine(cfg_.runtime_config_path);
    } else {
        engine::EngineConfig default_engine;
        default_engine.execution_mode              = engine::ExecutionMode::PerSession;
        default_engine.load_strategy               = engine::LoadStrategy::Lazy;
        default_engine.session.max_active_sessions = 4;
        runtime_.configure_engine(default_engine);
    }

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

    const std::string base_identity = !chat_llm_cfg_.system_prompt.empty()
                                          ? chat_llm_cfg_.system_prompt
                                          : cfg_.agent_identity_prompt;
    assembler_ = std::make_unique<ContextAssembler>(cfg_.budget, base_identity, &logger_);
    chat_llm_cfg_.system_prompt = assembler_->static_system_prompt();
    chat_llm_cfg_.session_id    = chat_session_id_;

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
    return true;
}

void ChatAgent::init_memory_pipeline(const std::string& abs_mem_dir) {
    memory::MemoryConfig mem_cfg;
    if (!cfg_.memory_config_path.empty() && fs::is_regular_file(cfg_.memory_config_path)) {
        mem_cfg = memory::load_memory_config(cfg_.memory_config_path);
    } else {
        mem_cfg.fingerprint_policy = memory::FingerprintMismatchPolicy::AutoRebuild;
    }
    mem_cfg.storage_dir = abs_mem_dir;

    std::string ts_err;
    if (!turn_stream_.open((fs::path(abs_mem_dir) / "turn_stream.sqlite").string(), ts_err, chat_session_id_)) {
        logger_.log(LogTag::Error, "TurnStreamStore gagal dibuka: " + ts_err);
    } else {
        focus_.configure(cfg_.recall, &logger_);
        focus_.restore(turn_stream_.load_focus_state());
        auto recent = turn_stream_.get_recent_turns(cfg_.budget.sliding_block_turns * 2);
        assembler_->restore_working_memory(recent);
        logger_.log(LogTag::System,
                    "turn_stream restored: working_msgs=" + std::to_string(recent.size()) +
                    " unconsolidated=" + std::to_string(turn_stream_.unconsolidated_count()) +
                    " warm_topic=" + (focus_.state().has_warm_topic() ? focus_.state().warm_topic_id : "none"));
    }

    const bool has_embed_cfg = !cfg_.embedding_config_path.empty() &&
                               fs::is_regular_file(cfg_.embedding_config_path);
    if (has_embed_cfg) {
        auto cached = std::make_shared<CachedEmbeddingAdapter>(std::make_shared<memory::RuntimeEmbeddingAdapter>(runtime_));
        memory_embedder_ = cached;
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
        } else {
            logger_.log(LogTag::Error, "Gagal inisialisasi MemoryEmbeddingAdapter: " + cfg_.embedding_config_path);
        }

        shared_intent_embedder_ = cached;
        if (cached->ready()) {
            if (!cfg_.intent_config_path.empty() && fs::is_regular_file(cfg_.intent_config_path)) {
                auto defs = std::make_shared<intent::IntentDefinitionSet>(
                    intent::load_definitions_from_json(cfg_.intent_config_path));
                auto rec = std::make_shared<intent::IntentRecognizer>(shared_intent_embedder_, defs);
                const std::string proto_cache = (fs::path(abs_mem_dir) / "intent_proto.bin").string();
                if (!rec->load_prototypes(proto_cache)) {
                    if (rec->build_prototypes()) (void)rec->save_prototypes(proto_cache);
                }
                if (rec->classifier().has_prototypes()) {
                    intent_bridge_.set_recognizer(rec);
                    intent_ready_ = true;
                    logger_.log(LogTag::System, "IntentRecognizer ready: " + cfg_.intent_config_path);
                }
            }
        } else {
            shared_intent_embedder_.reset();
        }
    } else {
        logger_.log(LogTag::System, "embedding.json tidak ditemukan -> berjalan tanpa vector memory");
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
}

void ChatAgent::init_persona(const std::string& abs_mem_dir) {
    if (!cfg_.persona.enabled) return;

    persona::PersonaConfig pcfg;
    pcfg.db_path                  = (fs::path(abs_mem_dir) / "persona.sqlite").string();
    pcfg.proto_cache_path         = (fs::path(abs_mem_dir) / "persona_proto.bin").string();
    pcfg.emotion_model_id         = cfg_.persona.emotion_model;
    pcfg.idle_decay_sec           = cfg_.persona.idle_decay_sec;
    pcfg.quick_reply_max_sec      = cfg_.persona.quick_reply_max_sec;
    pcfg.default_history_window   = cfg_.persona.default_history_window;
    pcfg.evolved_prune_min_weight = cfg_.persona.evolved_prune_min_weight;

    persona::PersonaLogSink log_bridge = [this](const std::string& tag,
                                                const std::string& summary,
                                                const std::string& detail) {
        const LogTag lt = (tag == "EMOTION") ? LogTag::Emotion : LogTag::Persona;
        logger_.log(lt, summary, detail);
    };

    auto emb = persona::wrap_intent_adapter(shared_intent_embedder_);
    auto res = persona_engine_.open(pcfg, std::move(emb), std::move(log_bridge));
    if (!res.ok()) {
        logger_.log(LogTag::Error, "PersonaEngine gagal dibuka: " + res.error_message);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        apply_persona_profile_locked();
    }

    if (turn_stream_.is_open()) {
        auto last2 = turn_stream_.get_recent_turns(2);
        if (last2.size() == 2 && last2[0].role == "user" && last2[1].role == "assistant") {
            persona_engine_.seed_history(last2[0].content, last2[1].content, 0, chat_session_id_);
        }
    }
}

void ChatAgent::init_cognitive_core(const std::string& abs_mem_dir) {
    if (!cfg_.cognitive.enabled) return;

    cognitive::CognitiveCoreConfig ccfg;
    ccfg.db_path                                = (fs::path(abs_mem_dir) / "cognitive.sqlite").string();
    ccfg.default_workspace_root                 = fs::absolute(fs::path(cfg_.cognitive.workspace_root)).string();
    ccfg.default_max_steps                      = cfg_.cognitive.default_max_steps;
    ccfg.tool_policy.allow_workspace_write_auto = cfg_.cognitive.allow_workspace_write_auto;

    cognitive::ExperienceMemoryProvider::Ptr mem_bridge;
    if (memory_ready_) {
        mem_bridge = std::make_shared<MemoryExperienceBridge>(&memory_store_);
    }

    cognitive::CognitiveLogSink log_bridge = [this](const std::string&,
                                                    const std::string& summary,
                                                    const std::string& detail) {
        logger_.log(LogTag::System, "[COGNITIVE] " + summary, detail);
    };

    std::string cerr;
    if (!cognitive_core_.open(ccfg, cerr, std::move(mem_bridge), std::move(log_bridge))) {
        logger_.log(LogTag::Error, "CognitiveCore gagal dibuka: " + cerr);
        return;
    }

    if (memory_ready_ && recaller_) {
        using cognitive::ToolResult;
        cognitive_core_.tools().register_tool({"memory_recall", "Cari memori relevan", "kueri",
            cognitive::ToolRiskTier::ReadOnly, 1800,
            [this](const std::string& args, const std::string&) -> ToolResult {
                std::lock_guard<std::mutex> lock(state_mtx_);
                auto signals = intent_bridge_.analyze(args);
                signals.suppress_recall = false;
                auto bundle = recaller_->recall(args, signals, now_epoch_ms(), false);
                std::string output;
                for (const auto& item : bundle.shallow_items)
                    output += memory_store_.render_record(item.record) + "\n";
                for (const auto& item : bundle.expansion_items)
                    output += memory_store_.render_record(item.record) + "\n";
                return {true, output.empty() ? "(tidak ada memori relevan ditemukan)" : output, {}};
            }});
        cognitive_core_.tools().register_tool({"memory_note", "Simpan observasi worker", "topik | observasi",
            cognitive::ToolRiskTier::WorkspaceWrite, 300,
            [this](const std::string& args, const std::string&) -> ToolResult {
                const auto split = args.find('|');
                const auto topic = trim_ws(args.substr(0, split));
                if (split == std::string::npos || topic.empty() ||
                    trim_ws(args.substr(split + 1)).empty())
                    return {false, {}, "Gunakan topik | observasi"};
                auto result = memory_store_.add("atomic.state", {
                    {"epistemic", "observation"},
                    {"metadata", {{"scope", "global"}}},
                    {"llm_content", {{"topic_label", topic}, {"text", trim_ws(args.substr(split + 1))}}}
                });
                if (!result.ok()) return {false, {}, result.error_message};
                auto saved = memory_store_.flush();
                return {saved.ok(), result.value.system.memory_id, saved.error_message};
            }});
    }

    auto& agents = cognitive_core_.agents();
    using Tier = cognitive::ToolRiskTier;
    agents.register_agent({"general", {"general"}, {}, "Koordinasikan hasil pekerjaan.", Tier::SideEffectExec, {}});
    agents.register_agent({"researcher", {"researcher", "memory", "search"},
        {"memory_recall", "memory_note", "fs_list", "fs_read", "fs_grep"},
        "Telusuri bukti dan laporkan temuan beserta sumber.", Tier::ReadOnly, {}});
    agents.register_agent({"coder", {"coder", "workspace"},
        {"fs_list", "fs_read", "fs_grep", "fs_write", "memory_recall"},
        "Terapkan perubahan sesuai tujuan.", Tier::WorkspaceWrite, {}});
    agents.register_agent({"critic", {"critic", "review", "verify"}, {"fs_read", "fs_grep", "memory_recall"},
        "Verifikasi hasil berdasarkan kriteria sukses.", Tier::ReadOnly, {}});

    // 1. Traits provider: baca dari PersonaProfile::extensions["cognitive"] + fallback AgentConfig
    cognitive_core_.set_traits_provider([this]() {
        cognitive::CognitiveTraits t;
        t.default_reply_max_defer_ms = cfg_.cognitive.default_reply_max_defer_ms;
        t.allow_deferred_reply       = cfg_.cognitive.allow_deferred_reply;
        t.allow_silence              = cfg_.cognitive.allow_silence;
        if (persona_engine_.is_open()) {
            const auto prof = persona_engine_.profile();
            if (prof.extensions.is_object() && prof.extensions.contains("cognitive")) {
                t = cognitive::CognitiveTraits::from_json(prof.extensions["cognitive"]);
            }
        }
        return t;
    });

    // 2. Affect provider: ambil EmotionState aktif dari PersonaEngine (model-agnostik)
    cognitive_core_.set_affect_provider([this](const std::string& sid) {
        cognitive::AffectContext a;
        if (persona_engine_.is_open()) {
            const auto snap = persona_engine_.snapshot(sid.empty() ? chat_session_id_ : sid);
            a.model_id      = snap.emotion_state.model_id;
            a.primary_tag   = snap.emotion_state.primary_tag;
            a.intensity     = snap.emotion_state.intensity;
            a.display_label = snap.display_label;
            a.dimensions    = snap.emotion_state.dimensions;
        }
        return a;
    });

    // 3. WorkerDecideFn -> sesi lam-worker (Single-Turn Clean Slate + GBNF opsional + abort_signal)
    worker_generate_ = [this](const std::string& sys_prompt,
                                                const std::string& user_prompt,
                                                const std::string& gbnf,
                                                const std::shared_ptr<std::atomic<bool>>& abort_sig,
                                                bool& cancelled_out,
                                                std::string& err_out) -> std::string {
        cancelled_out = false;
        engine::LlmConfig wcfg = writer_llm_cfg_;
        wcfg.session_id        = !cfg_.cognitive.worker_session_id.empty()
                                     ? cfg_.cognitive.worker_session_id
                                     : writer_session_id_;
        wcfg.system_prompt     = sys_prompt;

        engine::GenerationRequest req;
        req.session_id     = wcfg.session_id;
        engine::GenerationRequest::ChatMessage umsg;
        umsg.role    = "user";
        umsg.content = user_prompt;
        req.messages.push_back(std::move(umsg));
        req.max_tokens     = 256;
        req.strip_thinking = true;
        req.reset_generate = true;
        req.anchor_turn    = 1;
        req.abort_signal   = abort_sig;
        if (cfg_.cognitive.use_gbnf_grammar && !gbnf.empty()) {
            req.grammar_gbnf = gbnf;
            req.grammar_root = "root";
        }

        auto handle = runtime_.generate_async(wcfg, std::move(req), false, false);
        while (!handle.wait_for(std::chrono::milliseconds(20))) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
                handle.cancel();
                break;
            }
        }
        auto res = handle.get();
        if (!res.ok()) {
            err_out = res.error_message;
            return {};
        }
        if (res.value.finish_reason == engine::FinishReason::Cancelled ||
            (abort_sig && abort_sig->load(std::memory_order_relaxed))) {
            cancelled_out = true;
            return {};
        }
        return res.value.text;
    };
    cognitive_core_.set_worker_decide_fn(worker_generate_);

    // 4. DeferredReplyFn -> merakit balasan tertunda memakai lam-chat + progres goal
    cognitive_core_.set_deferred_reply_fn([this](const cognitive::AgendaIntention& reply_it,
                                                 const std::string& progress_ctx,
                                                 const std::shared_ptr<std::atomic<bool>>& abort_sig,
                                                 bool& cancelled_out) -> std::string {
        return generate_deferred_reply_text(reply_it, progress_ctx, abort_sig, cancelled_out);
    });

    // 5. MaintenanceFn -> menjalankan ConsolidationEngine di dalam slot agenda latar belakang
    cognitive_core_.set_maintenance_fn([this](const std::shared_ptr<std::atomic<bool>>& abort) {
        if (memory_ready_ && consolidator_) {
            (void)consolidator_->run_once("agenda", abort);
        }
    });

    cognitive_core_.start();
}

std::string ChatAgent::generate_deferred_reply_text(
        const cognitive::AgendaIntention& reply_it,
        const std::string& progress_context,
        const std::shared_ptr<std::atomic<bool>>& abort_sig,
        bool& cancelled_out) {
    cancelled_out = false;
    engine::LlmConfig lcfg;
    bool strip_think = true;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        lcfg        = chat_llm_cfg_;
        strip_think = strip_thinking_;
    }

    std::string extra_pos3 = "[STATUS PEKERJAAN]\n" + progress_context + "\n";
    if (persona_engine_.is_open()) {
        extra_pos3 += "Nada jawaban: " + persona_engine_.snapshot(chat_session_id_).display_label + ".\n";
    }

    AssembledContext ctx;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        auto signals = intent_bridge_.analyze(reply_it.cue_text);
        auto recall = recaller_->recall(reply_it.cue_text, signals, now_epoch_ms(), false);
        ctx = assembler_->assemble(reply_it.cue_text, recall, &memory_store_,
                                   focus_.state().warm_topic_label, extra_pos3);
    }

    engine::GenerationRequest req;
    req.session_id     = chat_session_id_;
    req.messages       = std::move(ctx.messages);
    req.max_tokens     = std::min(256, cfg_.budget.max_response_tokens);
    req.strip_thinking = strip_think;
    req.reset_generate = false;
    req.anchor_turn    = 0;
    req.abort_signal   = abort_sig;

    auto handle = runtime_.generate_async(lcfg, std::move(req), false, false);
    while (!handle.wait_for(std::chrono::milliseconds(20))) {
        if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
            handle.cancel();
            break;
        }
    }
    auto res = handle.get();
    if (!res.ok() || res.value.finish_reason == engine::FinishReason::Cancelled) {
        cancelled_out = true;
        return {};
    }
    return res.value.text;
}

bool ChatAgent::initialize(const AgentConfig& cfg, std::string& error_out) {
    cfg_            = cfg;
    strip_thinking_ = cfg.strip_thinking;

    (void)logger_.configure(cfg_.debug);
    logger_.log(LogTag::System,
                "initialize start: llm=" + cfg_.llm_chat_config_path +
                " embedding=" + cfg_.embedding_config_path +
                " memory_cfg=" + cfg_.memory_config_path);

    try {
        if (!init_runtime_and_llm(error_out)) return false;

        std::string storage_dir = "data/lam/memory";
        if (!cfg_.memory_config_path.empty() && fs::is_regular_file(cfg_.memory_config_path)) {
            storage_dir = memory::load_memory_config(cfg_.memory_config_path).storage_dir;
        }
        if (!cfg_.memory_storage_dir_override.empty()) {
            storage_dir = cfg_.memory_storage_dir_override;
        }
        const std::string abs_mem_dir = fs::absolute(fs::path(storage_dir)).string();

        init_memory_pipeline(abs_mem_dir);
        init_persona(abs_mem_dir);
        init_cognitive_core(abs_mem_dir);

        last_activity_ms_.store(now_epoch_ms(), std::memory_order_release);
        initialized_ = true;

        if ((memory_ready_ && cfg_.consolidation.enabled) ||
            (cfg_.enable_startup_greeting && persona_engine_.is_open())) {
            start_idle_monitor();
        }

        logger_.log(LogTag::System,
                    "initialize complete: model=" + model_name_ +
                    " memory=" + (memory_ready_ ? "on" : "off") +
                    " intent=" + (intent_ready_ ? "on" : "heuristic") +
                    " persona=" + (persona_engine_.is_open() ? "on" : "off") +
                    " cognitive=" + (cognitive_core_.is_open() ? "on" : "off"));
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

    const auto turn_started = std::chrono::steady_clock::now();
    struct ChatTurnGuard {
        std::atomic<bool>&        flag;
        std::atomic<int64_t>&     ts;
        cognitive::CognitiveCore& core;
        ChatTurnGuard(std::atomic<bool>& f, std::atomic<int64_t>& t, cognitive::CognitiveCore& c)
            : flag(f), ts(t), core(c) {
            flag.store(true, std::memory_order_release);
            ts.store(now_epoch_ms(), std::memory_order_release);
            if (core.is_open()) core.preempt_for_foreground();
        }
        ~ChatTurnGuard() {
            ts.store(now_epoch_ms(), std::memory_order_release);
            flag.store(false, std::memory_order_release);
            if (core.is_open()) core.release_foreground();
        }
    } turn_guard(in_chat_turn_, last_activity_ms_, cognitive_core_);
    greeting_abort_->store(true);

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

    // 2. Persona Appraisal (Emosi & Feedback Lapis A+B terlebih dahulu sebelum keputusan CognitiveCore!)
    std::optional<persona::AppraisalResult> appraised;
    if (persona_engine_.is_open()) {
        auto stim = persona::PersonaStimulus::from_prompt(user_input, "user", now, chat_session_id_);
        stim.context["topic"] = focus_.state().warm_topic_label;
        if (auto app = persona_engine_.appraise(stim); app.ok()) {
            appraised = std::move(app.value);
        }
    }

    // 3. CognitiveCore Appraisal: tentukan ReplyNow | DeferReply | NoReply
    WorkReference reference;
    int64_t reply_intention_id = 0;
    if (cognitive_core_.is_open()) {
        const std::string low = ascii_lower(user_input);
        const bool has_qmark  = (user_input.find('?') != std::string::npos);
        const bool passive    = looks_like_passive_comment(low);
        const bool task_req   = signals.spawn_goal;

        cognitive::IncomingMessageInput cin;
        cin.work_command = signals.work_command;
        if (signals.refers_to_work) {
            const auto choice = trim_ws(user_input);
            if (choice.size() > 1 && choice.front() == '#' && choice.find_first_not_of("0123456789", 1) == std::string::npos) {
                cognitive::AgendaIntention last;
                for (const auto& it : cognitive_core_.store().list_intentions(false, chat_session_id_))
                    if (it.kind == cognitive::IntentionKind::ReplyUser && it.intention_id > last.intention_id) last = it;
                if (last.payload.contains("pending_work_command")) {
                    cin.work_command = last.payload.at("pending_work_command").get<cognitive::WorkCommand>();
                    cin.work_instruction = last.payload.value("work_instruction", "");
                }
            }
            const auto target_query = cin.work_instruction.empty() ? user_input : choice + " " + cin.work_instruction;
            reference = resolve_work_reference(cognitive_core_.store(), chat_session_id_, target_query);
            if (reference.step) cin.referenced_goal_id = reference.step->goal_id;
        }
        cin.session_id         = chat_session_id_;
        cin.user_text          = user_input;
        cin.topic_id           = focus_.state().warm_topic_id;
        cin.now_ms             = now;
        cin.social_expectation = passive ? 0.15f : (has_qmark ? 0.85f : 0.65f);
        cin.urgency            = passive ? 0.10f : (has_qmark ? 0.65f : 0.45f);
        cin.spawns_goal        = task_req;
        cin.foreground_reply   = !task_req && !passive;
        if (task_req) {
            cin.goal_title      = user_input;
            cin.goal_importance = 0.80f;
        }

        if (signals.needs_plan && task_req) {
            auto memory = cognitive_core_.tools().execute("memory_recall", user_input, "");
            std::string prompt = user_input + "\nPecah permintaan ini menjadi langkah kerja dalam SUBGOALS. Gunakan after untuk prasyarat.";
            if (memory.ok) prompt += "\nMemori relevan:\n" + memory.output;
            bool cancelled = false;
            std::string error;
            logger_.log(LogTag::LlmChat, "request_goal_plan");
            auto raw = worker_generate_(cognitive::GoalPlanner::system_prompt({"general", "researcher", "coder", "critic"}),
                                        prompt, cognitive::GoalPlanner::gbnf_grammar(true), {}, cancelled, error);
            cin.plan = cognitive::GoalPlanner::parse_plan(raw);
            if (!cin.plan || cin.plan->subgoals.empty()) {
                logger_.log(LogTag::System, "GoalPlanner memakai DAG cadangan untuk permintaan kompleks", error);
                cognitive::ParsedGoalPlan plan;
                plan.title = user_input;
                plan.success = "Seluruh bagian permintaan pengguna selesai dan diperiksa.";
                plan.capability = "general";
                plan.importance = cin.goal_importance;
                plan.subgoals = {{"Susun kerangka dan kriteria tiap bagian", "researcher", {}},
                                 {"Kerjakan seluruh bagian sesuai kerangka", "general", {1}},
                                 {"Periksa kelengkapan hasil terhadap permintaan pengguna", "critic", {2}}};
                cin.plan = std::move(plan);
            }
        }
        const auto cres    = cognitive_core_.submit_user_message(cin);
        reply_intention_id = cres.reply_intention_id;
        if (!cres.work_confirmation.empty()) reference.clarification = cres.work_confirmation;

        if (cres.decision.kind == cognitive::ReplyDecisionKind::NoReply) {
            if (cb.on_log) cb.on_log("[COGNITIVE] Memilih diam (" + cres.decision.reason + ")");
            if (turn_stream_.is_open()) {
                (void)turn_stream_.append_turn("user", user_input, signals.priority_remember, now);
            }
            return "";
        }
        if (cres.decision.kind == cognitive::ReplyDecisionKind::DeferReply) {
            if (cb.on_log) {
                cb.on_log("[COGNITIVE] Balasan ditunda (" + cres.decision.reason +
                          ") — worker mengerjakan agenda terlebih dulu");
            }
            if (turn_stream_.is_open()) {
                (void)turn_stream_.append_turn("user", user_input, signals.priority_remember, now);
            }
            return "";
        }
    }

    const bool fast_reply = !signals.spawn_goal && !signals.needs_reasoning;
    // 4. Read Path 2-Lapis (Non-LLM)
    RecallBundle recall_bundle;
    if (memory_ready_ && recaller_) {
        if (cb.on_log) cb.on_log("[MEMORY] Menelusuri memori aktif & asosiasi...");
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            auto recall_signals = signals;
            if (fast_reply) {
                recall_signals.expand = {};
                if (recall_signals.query_clauses.size() > 1)
                    recall_signals.query_clauses = {user_input};
            }
            recall_bundle = recaller_->recall(user_input, recall_signals, now);
            if (fast_reply && recall_bundle.shallow_items.size() > 1)
                recall_bundle.shallow_items.resize(1);
            if (turn_stream_.is_open()) (void)turn_stream_.save_focus_state(focus_.state());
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

    // 5. Persona Guidance (dipilih hanya karena AI memutuskan ReplyNow!)
    std::string extra_pos3;
    std::string resolved_intent_tag = "casual";

    if (persona_engine_.is_open() && appraised.has_value()) {
        resolved_intent_tag = appraised->resolved_intent_tag;
        const auto& tone = appraised->emotion_transition.display_label;
        extra_pos3 += "Nada jawaban: " + tone + ".\n";
        if (appraised->feedback.is_greeting)
            extra_pos3 += "Waktu lokal: " + appraised->greeting.time_label_id + ".\n";
        if (cb.on_log) cb.on_log("[PERSONA] " + tone + " intent=" + resolved_intent_tag);
    }

    if (reference.step) {
        const auto& goal = *reference.step;
        extra_pos3 += "Pekerjaan #" + std::to_string(reference.root_id) + "\n";
        if (auto root = cognitive_core_.store().get_goal(reference.root_id);
            root && root->metadata.value("work_paused", false)) extra_pos3 += "Pengerjaan ditunda pengguna.\n";
        extra_pos3 += "Tujuan #" + std::to_string(goal.goal_id) + ": " + goal.title + "\nStatus: " +
                      cognitive::goal_status_name(goal.status) + "\n";
        const auto steps = cognitive_core_.store().list_steps(goal.goal_id, 1);
        if (!goal.result_summary.empty()) extra_pos3 += "Hasil: " + goal.result_summary + "\n";
        else if (!steps.empty()) extra_pos3 += "Langkah terakhir: " + steps.front().observation_summary + "\n";
        const auto children = cognitive_core_.store().list_goals(false, goal.goal_id);
        if (!children.empty()) {
            const auto done = std::count_if(children.begin(), children.end(), [](const auto& child) {
                return child.status == cognitive::GoalStatus::Achieved;
            });
            extra_pos3 += "Subgoal tercapai: " + std::to_string(done) + "/" + std::to_string(children.size()) + "\n";
        }
    }
    if (signals.needs_reasoning && !signals.spawn_goal)
        extra_pos3 += "Pertimbangkan informasi yang relevan dan jelaskan alasan kesimpulanmu secara ringkas.\n";

    // 6. Context Assembly (4 Posisi)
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
            extra_pos3, fast_reply);
    }

    if (logger_.enabled() && logger_.config().log_full_prompt) {
        std::ostringstream pdetail;
        pdetail << "session=" << chat_session_id_ << " msgs=" << ctx.messages.size() << "\n";
        for (size_t i = 0; i < ctx.messages.size(); ++i) {
            pdetail << "[" << i << "] " << ctx.messages[i].role << ": " << ctx.messages[i].content << "\n";
        }
        logger_.log(LogTag::LlmChat, "request_prompt", pdetail.str());
    }

    // 7. Satu Kali Panggilan LLM Chat Utama
    engine::GenerationRequest req;
    req.session_id      = chat_session_id_;
    req.messages        = std::move(ctx.messages);
    req.max_tokens      = cfg_.budget.max_response_tokens;
    req.strip_thinking  = strip_think;
    double turn_ttft_ms = -1;
    req.on_token = [&](const std::string& piece) {
        if (!piece.empty() && turn_ttft_ms < 0)
            turn_ttft_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - turn_started).count();
        if (cb.on_token) cb.on_token(piece);
    };
    req.on_reasoning    = cb.on_reasoning;
    req.on_prompt_ready = cb.on_prompt_ready;
    req.abort_signal    = cb.abort_signal;
    req.reset_generate  = false;
    req.anchor_turn     = 0;

    engine::Result<engine::GenerationResult> res;
    if (!reference.clarification.empty()) {
        res.value.text = reference.clarification;
        res.value.finish_reason = engine::FinishReason::EOG;
        res.value.success = true;
        req.on_token(res.value.text);
    } else {
        if (cb.on_log) cb.on_log("[LLM] Menjalankan inferensi...");
        logger_.log(LogTag::LlmChat, std::string("request_reply route=") +
                    (signals.spawn_goal ? "work" : signals.needs_reasoning ? "reasoning" : "fast"));
        res = runtime_.generate(llm_cfg_snapshot, req, /*stream=*/true, /*collect_metrics=*/true);
    }

    if (!res.ok()) {
        const std::string err_msg =
            std::string(engine::operation_status_name(res.status)) + ": " + res.error_message;
        logger_.log(LogTag::Error, "LLM generate gagal: " + err_msg);
        throw std::runtime_error(err_msg);
    }

    const auto& m = res.value.metrics;
    logger_.log(LogTag::LlmChat, "prompt_tokens=" + std::to_string(m.prompt_tokens) +
        " reused=" + std::to_string(m.reused_tokens) + " ttft_ms=" + std::to_string(m.ttft_ms) +
        " turn_ttft_ms=" + std::to_string(turn_ttft_ms));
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

    // 8. Post-Turn
    const bool cancelled_empty =
        (res.value.finish_reason == engine::FinishReason::Cancelled) && res.value.text.empty();

    if (!cancelled_empty) {
        if (reply_intention_id > 0) (void)cognitive_core_.mark_intention_fulfilled(reply_intention_id);

        const int64_t end_ts = now_epoch_ms();
        const int64_t u_tid  = turn_stream_.is_open()
                                   ? turn_stream_.append_turn("user", user_input, signals.priority_remember, now)
                                   : 0;
        const int64_t a_tid  = turn_stream_.is_open()
                                   ? turn_stream_.append_turn("assistant", res.value.text, false, end_ts)
                                   : 0;

        bool pressure_triggered = false;
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            assembler_->append_clean_turn({u_tid, "user", user_input, 0, signals.priority_remember});
            assembler_->append_clean_turn({a_tid, "assistant", res.value.text, 0, false});
            pressure_triggered = assembler_->needs_consolidation_pressure();
        }

        if (persona_engine_.is_open()) {
            persona::ResponseRecord rec;
            rec.session_id        = chat_session_id_;
            rec.stimulus_role     = "user";
            rec.stimulus_text     = user_input;
            rec.response_role     = "assistant";
            rec.response_text     = res.value.text;
            rec.intent_tag        = resolved_intent_tag;
            rec.now_ms            = end_ts;
            (void)persona_engine_.record_response(rec);
        }

        if (pressure_triggered && memory_ready_ && cfg_.consolidation.enabled) {
            if (cognitive_core_.is_open()) {
                (void)cognitive_core_.schedule_maintenance("pressure", 0.45f, chat_session_id_);
            } else if (consolidator_) {
                (void)consolidator_->trigger_async("pressure");
            }
        }
    } else {
        runtime_.reset_session(chat_session_id_);
    }

    return res.value.text;
}

std::string ChatAgent::cognitive_status_line() const {
    if (!cognitive_core_.is_open()) return "[COGNITIVE: off]";
    const auto snap = cognitive_core_.snapshot();
    std::string line = cognitive::CognitiveCore::format_status_line(snap);
    if (snap.unread_outbox_count > 0) {
        line += " | outbox:" + std::to_string(snap.unread_outbox_count);
    }
    return line;
}

std::string ChatAgent::goals_summary() const {
    if (!cognitive_core_.is_open()) return "CognitiveCore nonaktif.";
    const auto goals = cognitive_core_.store().list_goals(true);
    if (goals.empty()) return "Belum ada Goal aktif.";
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    for (const auto& g : goals) {
        oss << "#" << g.goal_id;
        if (g.parent_goal_id > 0) oss << " (sub #" << g.parent_goal_id << ")";
        oss << " [" << cognitive::goal_status_name(g.status)
            << " | " << cognitive::difficulty_class_name(g.difficulty)
            << " | imp=" << std::fixed << std::setprecision(2) << g.importance
            << " ease=" << g.ease
            << " step=" << g.step_count << "/" << g.max_steps
            << " br=" << g.branch_count << "] " << g.title << "\n";
    }
    return oss.str();
}

std::string ChatAgent::agents_summary() const {
    std::string result;
    for (const auto& p : cognitive_core_.agents().list()) {
        result += p.agent_id + " [" + cognitive::tool_risk_tier_name(p.max_risk_tier) + "]";
        for (const auto& cap : p.capabilities) result += " " + cap;
        result += "\n";
    }
    return result;
}

std::string ChatAgent::agenda_summary() const {
    if (!cognitive_core_.is_open()) return "CognitiveCore nonaktif.";
    const auto ints = cognitive_core_.store().list_intentions(true);
    if (ints.empty()) return "Agenda niat saat ini kosong.";
    const int64_t now = now_epoch_ms();
    std::ostringstream oss;
    for (const auto& it : ints) {
        oss << "I#" << it.intention_id
            << " [" << cognitive::intention_kind_name(it.kind)
            << " | " << cognitive::intention_status_name(it.status) << "]";
        if (it.linked_goal_id > 0) oss << " -> Goal#" << it.linked_goal_id;
        if (it.has_defer_deadline()) {
            const int64_t rem = std::max<int64_t>(0, (it.defer_deadline_ms() - now + 999) / 1000);
            oss << " (sisa tunda " << rem << "s)";
        }
        if (!it.cue_text.empty()) oss << " : " << it.cue_text;
        oss << "\n";
    }
    return oss.str();
}

std::string ChatAgent::add_goal_now(const std::string& title, float importance) {
    if (!cognitive_core_.is_open()) return "CognitiveCore nonaktif.";
    if (title.empty()) return "Gunakan: /goal add <judul tujuan>";
    const int64_t gid = cognitive_core_.create_user_goal(
        title, "", importance, focus_.state().warm_topic_id, "", 0, chat_session_id_);
    if (gid <= 0) return "Gagal membuat Goal.";
    const auto g = cognitive_core_.store().get_goal(gid);
    return "Goal #" + std::to_string(gid) + " dibuat (" +
           (g ? cognitive::difficulty_class_name(g->difficulty) : "medium") + "): " + title;
}

std::string ChatAgent::approve_goal_now(int64_t goal_id) {
    if (!cognitive_core_.is_open()) return "CognitiveCore nonaktif.";
    std::string msg;
    (void)cognitive_core_.approve_goal(goal_id, msg);
    return msg;
}

std::string ChatAgent::deny_goal_now(int64_t goal_id, const std::string& reason) {
    if (!cognitive_core_.is_open()) return "CognitiveCore nonaktif.";
    return cognitive_core_.deny_goal(goal_id, reason)
               ? ("Izin untuk Goal #" + std::to_string(goal_id) + " ditolak.")
               : ("Goal #" + std::to_string(goal_id) + " tidak sedang menunggu izin.");
}

std::string ChatAgent::cancel_goal_now(int64_t goal_id) {
    if (!cognitive_core_.is_open()) return "CognitiveCore nonaktif.";
    return cognitive_core_.cancel_goal(goal_id)
               ? ("Goal #" + std::to_string(goal_id) + " dibatalkan.")
               : ("Goal #" + std::to_string(goal_id) + " tidak ditemukan.");
}

std::vector<cognitive::ProactiveOutboxItem> ChatAgent::drain_outbox() {
    if (!cognitive_core_.is_open()) return {};
    return cognitive_core_.store().pop_undelivered_outbox(chat_session_id_, 10);
}

void ChatAgent::prepare_first_prompt() {
    engine::GenerationRequest req;
    engine::LlmConfig config;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        config = chat_llm_cfg_;
        req.messages = assembler_->assemble("", {}, nullptr).messages;
    }
    // The final user slot marks the boundary. Its content is never decoded.
    req.anchor_turn = static_cast<uint32_t>(std::count_if(req.messages.begin(), req.messages.end(),
        [](const auto& msg) { return msg.role == "user"; }));
    req.session_id = chat_session_id_;
    req.max_tokens = 0;
    req.prepare_prefix_only = true;
    const auto res = runtime_.generate(config, req, false, true);
    if (res.ok()) {
        logger_.log(LogTag::System, "Prefix chat siap: tokens=" + std::to_string(res.value.metrics.prompt_tokens) +
            " reused=" + std::to_string(res.value.metrics.reused_tokens) +
            " total_ms=" + std::to_string(res.value.metrics.total_time_ms));
    } else {
        logger_.log(LogTag::System, "Persiapan prefix dilewati: " + res.error_message);
    }
}

std::string ChatAgent::generate_startup_greeting() {
    if (!initialized_ || !persona_engine_.is_open() || !cfg_.enable_startup_greeting) return "";

    const int64_t now = now_epoch_ms();
    auto stim = persona::PersonaStimulus::system_event("startup_greeting", now, chat_session_id_);
    stim.context["topic"] = focus_.state().warm_topic_label;

    auto app = persona_engine_.appraise(stim);
    if (!app.ok() || !app.value.startup_plan.has_value()) return "";

    auto gq   = persona::GuidanceQuery::from_appraisal(app.value);
    auto guid = persona_engine_.select_guidance(gq);
    if (!guid.ok()) return "";

    const auto& emotion = guid.value.emotion_state;
    persona::PersonaExemplar variant;
    variant.id = "idle_greeting:" + chat_session_id_ + ":" + emotion.primary_tag + ":" + emotion.intensity;
    variant.origin = "evolved";
    variant.intent_tag = "startup_greeting";
    variant.emotion = emotion.primary_tag;
    variant.intensity = emotion.intensity;
    variant.cue_text = "Pengguna membuka aplikasi.";
    std::string greeting = "Selamat " + app.value.greeting.time_label_id + "! Mau ngobrol tentang apa?";
    if (auto cached = persona_engine_.store().get_exemplar(variant.id)) {
        greeting = cached->reply_text;
    } else {
        for (const auto& selected : guid.value.exemplars) {
            if (selected.exemplar.intent_tag == "startup_greeting" && !selected.exemplar.reply_text.empty()) {
                greeting = selected.exemplar.reply_text;
                break;
            }
        }
    }
    variant.reply_text = greeting;
    {
        std::lock_guard<std::mutex> lock(monitor_mtx_);
        pending_greeting_ = std::move(variant);
    }

    persona::ResponseRecord rec;
    rec.session_id                 = chat_session_id_;
    rec.response_text              = greeting;
    rec.intent_tag                 = "startup_greeting";
    rec.now_ms                     = now_epoch_ms();
    rec.stage_for_feedback         = false;
    rec.remember_as_proactive_note = false;
    (void)persona_engine_.record_response(rec);
    return greeting;
}

std::string ChatAgent::persona_summary() const {
    if (!persona_engine_.is_open()) return "Persona : NONAKTIF";
    const auto snap = persona_engine_.snapshot(chat_session_id_);
    const auto& prof = snap.profile;
    const auto& es   = snap.emotion_state;
    const auto& st   = snap.stats;

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "Persona     : " << prof.name << " (" << prof.persona_id << ", lang=" << prof.language << ")\n"
        << "Emosi Aktif : " << snap.display_label
        << " [" << es.model_id << ": " << es.primary_tag << "/" << es.intensity
        << ", v=" << std::fixed << std::setprecision(2) << es.dimension("valence", 0.0f)
        << ", a=" << es.dimension("arousal", 0.3f) << "]\n"
        << "Baseline    : " << prof.baseline_emotion << "/" << prof.baseline_intensity << "\n"
        << "Matcher     : " << (snap.using_embeddings ? "embedding" : "lexical")
        << " (triggers=" << st.total_triggers << ")\n"
        << "Exemplars   : seed=" << st.seed_exemplars
        << ", evolved=" << st.evolved_exemplars
        << ", embedded=" << st.embedded_exemplars
        << " | staging=" << st.staging_count << "\n"
        << "DB Path     : " << snap.db_path;
    return oss.str();
}

std::string ChatAgent::reload_persona() {
    if (!persona_engine_.is_open()) return "Persona tidak aktif.";
    if (in_chat_turn_.load(std::memory_order_acquire)) return "Tunggu generasi selesai.";
    auto rep = persona_engine_.reload();
    if (!rep.ok()) return "Reload persona gagal: " + rep.error_message;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        apply_persona_profile_locked();
    }
    runtime_.reset_session(chat_session_id_);
    return "Persona dimuat ulang (backfill=" + std::to_string(rep.value.backfilled_embeddings) + ").";
}

std::string ChatAgent::reset_emotion() {
    if (!persona_engine_.is_open()) return "Persona tidak aktif.";
    auto res = persona_engine_.reset_emotion(now_epoch_ms(), chat_session_id_);
    if (!res.ok()) return "Reset emosi gagal: " + res.error_message;
    return "Emosi dikembalikan ke baseline: " + persona_engine_.snapshot(chat_session_id_).display_label + ".";
}

std::string ChatAgent::remember_now(const std::string& text) {
    if (text.empty()) return "Gunakan: /remember <informasi yang ingin diingat>";
    const int64_t now = now_epoch_ms();
    if (turn_stream_.is_open()) (void)turn_stream_.append_turn("user", "[!INGAT] " + text, true, now);
    if (!memory_ready_) return "Tercatat di antrean [!INGAT] (MemoryStore belum aktif).";

    const auto& fs = focus_.state();
    const std::string topic_id    = fs.has_warm_topic() ? fs.warm_topic_id : "T-UMUM-CATATAN";
    const std::string topic_label = fs.has_warm_topic() ? fs.warm_topic_label : "Umum/Catatan";
    const std::string domain      = fs.has_warm_topic() ? fs.warm_domain : "Umum";

    auto r = memory_store_.add("atomic.fact", {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", fs.has_warm_topic() ? "topic" : "global"},
                      {"domain", domain}, {"topic_id", topic_id}, {"priority_marked", true}}},
        {"llm_content", {{"topic_label", topic_label}, {"text", text}}}
    });
    if (!r.ok()) return "Gagal menyimpan memori: " + r.error_message;
    (void)memory_store_.flush();
    return "Disimpan sebagai Fakta User [" + r.value.system.memory_id + "] (" + topic_label + ").";
}

std::string ChatAgent::consolidate_now() {
    if (!memory_ready_ || !consolidator_) return "Konsolidasi tidak tersedia.";
    consolidator_->preempt_for_chat();
    auto sum = consolidator_->run_once("manual");
    if (!sum.error_message.empty()) return "Konsolidasi gagal: " + sum.error_message;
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
        << sum.atomics_contradicted << " contradict";
    return oss.str();
}

std::string ChatAgent::memory_summary() const {
    std::ostringstream oss;
    if (!memory_ready_) {
        oss << "MemoryStore : NONAKTIF\n";
    } else {
        const auto st = memory_store_.stats();
        oss << "MemoryStore : AKTIF (" << (st.read_only_mode ? "READ-ONLY" : "RW") << ")\n"
            << "Total Data  : " << st.total_records << " (aktif=" << st.active_surface_count
            << ", episode=" << st.active_deep_count << ")\n"
            << "Graf H-CSR  : " << st.total_graph_edges << " edges / " << st.total_csr_chunks << " chunks\n";
    }
    const auto& fs = focus_.state();
    oss << "Topik Hangat: " << (fs.has_warm_topic() ? (fs.warm_topic_id + " (" + fs.warm_topic_label + ")") : "Netral") << "\n"
        << "Antrean Tulis: " << (turn_stream_.is_open() ? turn_stream_.unconsolidated_count() : 0) << " pesan";
    return oss.str();
}

std::string ChatAgent::recent_trace(size_t n) const {
    auto lines = logger_.recent_entries(n);
    if (lines.empty()) return logger_.enabled() ? "Belum ada entri trace." : "Debug trace nonaktif.";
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
    return next;
}

void ChatAgent::reset() {
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        if (assembler_) assembler_->clear_working_memory();
    }
    if (initialized_) runtime_.reset_session(chat_session_id_);
}

void ChatAgent::prepare_idle_greeting() {
    persona::PersonaExemplar variant;
    {
        std::lock_guard<std::mutex> lock(monitor_mtx_);
        if (!pending_greeting_) return;
        greeting_abort_->store(false);
        if (stop_monitor_.load() || in_chat_turn_.load()) return;
        variant = *pending_greeting_;
    }
    engine::LlmConfig config;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        config = chat_llm_cfg_;
    }
    config.session_id = chat_session_id_ + "-greeting";
    config.persistent_cache = false;
    engine::GenerationRequest req;
    req.session_id = config.session_id;
    req.reset_generate = true;
    req.strip_thinking = true;
    req.abort_signal = greeting_abort_;
    req.max_tokens = std::min(cfg_.persona.startup_greeting_max_tokens, cfg_.budget.max_response_tokens);
    engine::GenerationRequest::ChatMessage cue;
    cue.role = "user";
    cue.content = "Tulis satu kalimat sapaan pembuka baru sesuai persona, dengan emosi " +
        variant.emotion + " dan intensitas " + variant.intensity +
        ". Gunakan bahasa Indonesia. Jangan menyebut waktu atau topik tertentu. "
        "Tulis hanya satu sapaan baru.";
    req.messages.push_back(std::move(cue));
    auto result = runtime_.generate(config, req, false, false);
    runtime_.reset_session(config.session_id);
    if (greeting_abort_->load()) return;
    {
        std::lock_guard<std::mutex> lock(monitor_mtx_);
        pending_greeting_.reset();
    }
    if (result.ok() && (result.value.finish_reason == engine::FinishReason::EOG ||
                        result.value.finish_reason == engine::FinishReason::StopString) &&
        result.value.text.find_first_not_of(" \t\r\n") != std::string::npos) {
        variant.reply_text = result.value.text;
        if (persona_engine_.store().upsert_exemplar(variant))
            logger_.log(LogTag::Persona, "Sapaan idle disimpan: " + variant.emotion + "/" + variant.intensity);
    }
}

void ChatAgent::start_idle_monitor() {
    stop_monitor_.store(false, std::memory_order_release);
    monitor_thread_ = std::thread([this]() { idle_monitor_loop(); });
}

void ChatAgent::stop_idle_monitor() {
    stop_monitor_.store(true, std::memory_order_release);
    greeting_abort_->store(true);
    monitor_cv_.notify_all();
    if (monitor_thread_.joinable()) monitor_thread_.join();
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
        const int64_t idle_ms = now_epoch_ms() - last_activity_ms_.load(std::memory_order_acquire);
        if (idle_ms >= cfg_.consolidation.idle_trigger_sec * 1000) {
            prepare_idle_greeting();
        }
        if (!cfg_.consolidation.enabled || !memory_ready_ || !turn_stream_.is_open()) continue;
        if (turn_stream_.unconsolidated_count() < cfg_.consolidation.min_turns_for_consolidation) continue;

        if (!in_chat_turn_.load() && !stop_monitor_.load() && idle_ms >= cfg_.consolidation.idle_trigger_sec * 1000) {
            if (cognitive_core_.is_open()) {
                (void)cognitive_core_.schedule_maintenance("idle", 0.20f, chat_session_id_);
            } else if (consolidator_ && !consolidator_->is_running()) {
                (void)consolidator_->trigger_async("idle");
            }
        }
    }
}

void ChatAgent::shutdown() {
    if (!initialized_) return;
    stop_idle_monitor();
    if (cognitive_core_.is_open()) cognitive_core_.close();
    if (consolidator_) consolidator_->shutdown();
    if (persona_engine_.is_open()) persona_engine_.close();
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
        << "Sessions   : chat=" << chat_session_id_ << ", writer=" << writer_session_id_
        << ", worker=" << cfg_.cognitive.worker_session_id << "\n"
        << "Context    : " << chat_llm_cfg_.context.n_ctx << " hard / "
        << cfg_.budget.soft_budget_tokens << " soft\n"
        << "Memory     : " << (memory_ready_ ? "aktif" : "nonaktif")
        << " | Intent: " << (intent_ready_ ? "embedding" : "heuristik") << "\n"
        << "Persona    : " << (persona_engine_.is_open()
                                   ? persona_engine_.snapshot(chat_session_id_).display_label
                                   : "nonaktif") << "\n"
        << "Cognitive  : " << cognitive_status_line() << "\n"
        << "Working    : " << turn_count() << " pasang giliran";
    return oss.str();
}

} // namespace simulacrum::agent
