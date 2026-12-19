#include <nlohmann/json.hpp>

#include "agent/pipeline/cached_embedding_adapter.hpp"
#include "agent/pipeline/work_reference.hpp"
#include "agent/app/chat_agent.hpp"

#include "intent-recognizer/intent_definition.hpp"
#include "intent-recognizer/intent_recognizer.hpp"
#include "memory/memory_config.hpp"
#include "persona/persona_prompt_formatter.hpp"
#include "agent/pipeline/post_write_gatekeeper.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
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

bool looks_like_knowledge_question(const std::string& text) {
    const std::string low = ascii_lower(trim_ws(text));
    if (low.find('?') != std::string::npos) return true;
    static const std::vector<std::string> cues = {
        "apa ", "apa itu", "siapa ", "kapan ", "di mana", "dimana", "kenapa ", "mengapa ",
        "bagaimana ", "berapa ", "apakah ", "jelaskan ", "sebutkan ", "uraikan ",
        "what ", "who ", "when ", "where ", "why ", "how ", "which ", "explain ", "describe "
    };
    return std::any_of(cues.begin(), cues.end(), [&](const auto& cue) {
        return low == cue || low.rfind(cue, 0) == 0 || low.find(" " + cue) != std::string::npos;
    });
}

bool looks_like_wait_ack(const std::string& text) {
    const std::string low = ascii_lower(trim_ws(text));
    if (low.empty()) return true;
    if (low.size() < 48 && (low.find("sebentar") != std::string::npos ||
        low.find("tunggu") != std::string::npos || low.find("kucek") != std::string::npos ||
        low.find("kuperiksa") != std::string::npos || low.find("cek dulu") != std::string::npos)) return true;
    return false;
}

// Suppress only the retired control prefixes while streaming. @REPLY is a
// wrapper around user-facing text, so keep its payload; @INTENT was a
// control-only line and must not be shown.
class LegacyProtocolStreamFilter {
public:
    std::string feed(const std::string& piece) {
        std::string out;
        for (char ch : piece) {
            if (drop_intent_line_) {
                if (ch == '\n') {
                    drop_intent_line_ = false;
                    at_line_start_ = true;
                    out.push_back(ch);
                }
                continue;
            }
            if (at_line_start_ || !prefix_.empty()) {
                prefix_.push_back(ch);
                size_t first = 0;
                while (first < prefix_.size() && std::isspace(static_cast<unsigned char>(prefix_[first])) &&
                       prefix_[first] != '\n' && prefix_[first] != '\r') ++first;
                const auto lower_prefix = ascii_lower(prefix_.substr(first));
                if (is_prefix(lower_prefix, "@reply:")) {
                    if (lower_prefix == "@reply:") {
                        prefix_.clear();
                        at_line_start_ = false;
                    }
                    continue;
                }
                if (is_prefix(lower_prefix, "@intent:")) {
                    if (lower_prefix == "@intent:") {
                        prefix_.clear();
                        drop_intent_line_ = true;
                    }
                    continue;
                }
                out += prefix_;
                at_line_start_ = !prefix_.empty() && prefix_.back() == '\n';
                prefix_.clear();
                continue;
            }
            out.push_back(ch);
            at_line_start_ = ch == '\n';
        }
        return out;
    }

    std::string finish() {
        std::string out;
        if (!drop_intent_line_) out.swap(prefix_);
        else prefix_.clear();
        at_line_start_ = !out.empty() && out.back() == '\n';
        drop_intent_line_ = false;
        return out;
    }

private:
    static bool is_prefix(const std::string& value, const std::string& target) {
        return value.size() <= target.size() && target.compare(0, value.size(), value) == 0;
    }

    bool at_line_start_ = true;
    bool drop_intent_line_ = false;
    std::string prefix_;
};



} // namespace

ChatAgent::~ChatAgent() {
    shutdown();
}

void ChatAgent::set_clock(nexus::IClock::Ptr clock) {
    if (initialized_) throw std::logic_error("clock must be injected before ChatAgent::initialize");
    clock_ = std::move(clock);
}

nexus::IClock::Ptr ChatAgent::clock() const {
    return clock_;
}

nexus::NexusHub& ChatAgent::nexus_hub() {
    if (!nexus_hub_) throw std::logic_error("NexusHub is not initialized");
    return *nexus_hub_;
}

int64_t ChatAgent::now_wall_ms() const {
    return clock_ ? clock_->now_wall_ms() : now_epoch_ms();
}

std::string ChatAgent::nexus_summary() const {
    if (!nexus_hub_) return "Nexus: belum diinisialisasi";
    const auto endpoints = nexus_hub_->list_endpoints();
    const auto stats = nexus_hub_->stats();
    size_t dynamic_tools = 0;
    if (nexus_tool_bridge_) {
        for (const auto& endpoint : endpoints)
            dynamic_tools += nexus_tool_bridge_->registered_tools_for(endpoint.endpoint_id).size();
    }
    std::ostringstream output;
    output << "Nexus endpoints=" << stats.connected_endpoints
           << " dynamic_tools=" << dynamic_tools
           << " timers=" << stats.active_timers
           << " routed=" << stats.messages_routed
           << " dropped=" << stats.messages_dropped << '\n';
    for (const auto& endpoint : endpoints)
        output << "- " << endpoint.endpoint_id << " (" << nexus::endpoint_role_name(endpoint.roles.empty()
            ? nexus::EndpointRole::UserIo : endpoint.roles.front()) << ")\n";
    return output.str();
}

std::string ChatAgent::reload_nexus_manifests() {
    if (!nexus_hub_) return "Nexus belum diinisialisasi";
    const auto result = nexus_hub_->reload_manifests();
    if (!result.ok()) return "Reload Nexus gagal: " + result.error_message;
    return "Manifest Nexus diperbarui; perubahan=" + std::to_string(result.value);
}

void ChatAgent::publish_cognitive_context(const std::string& tier, const std::string& system_prompt,
                                          const std::string& user_prompt, const std::string& output) {
    CognitiveContextSnapshot snapshot;
    snapshot.tier = tier;
    snapshot.system_prompt = system_prompt;
    snapshot.input = user_prompt;
    snapshot.output = output.empty() ? "(menunggu hasil inferensi)" : output;

    const std::string memory_marker = "[MEMORI RELEVAN]";
    const auto memory_pos = user_prompt.find(memory_marker);
    if (memory_pos != std::string::npos) {
        const auto start = memory_pos + memory_marker.size();
        auto end = user_prompt.find("\n[", start);
        if (end == std::string::npos) end = user_prompt.size();
        snapshot.memory = user_prompt.substr(start, end - start);
        while (!snapshot.memory.empty() && (snapshot.memory.front() == '\n' || snapshot.memory.front() == ' '))
            snapshot.memory.erase(snapshot.memory.begin());
    }

    std::lock_guard<std::mutex> lock(cognitive_context_mtx_);
    auto it = std::find_if(pending_cognitive_contexts_.begin(), pending_cognitive_contexts_.end(),
                           [&](const auto& item) { return item.tier == tier; });
    if (it == pending_cognitive_contexts_.end()) pending_cognitive_contexts_.push_back(std::move(snapshot));
    else *it = std::move(snapshot);
}

std::vector<ChatAgent::CognitiveContextSnapshot> ChatAgent::drain_cognitive_contexts() {
    std::lock_guard<std::mutex> lock(cognitive_context_mtx_);
    std::vector<CognitiveContextSnapshot> contexts;
    contexts.swap(pending_cognitive_contexts_);
    return contexts;
}

void ChatAgent::set_memory_context_callback(std::function<void(const std::string&)> cb) {
    std::lock_guard<std::mutex> lock(state_mtx_);
    memory_ui_cb_ = std::move(cb);
}

std::string ChatAgent::tier1_tool_protocol_prompt() const {
    std::string tools = "fs_read, fs_list, fs_grep";
    if (memory_ready_) tools += ", memory_recall";
    tools += ", deep_plan";
    return "ATURAN PEMANGGILAN ALAT:\n"
        "- Untuk setiap jawaban informasional, gunakan hanya record relevan yang disediakan di [MEMORI AKTIF], [EKSPANSI ASOSIASI], atau [MEMORI RELEVAN]. Riwayat chat dan pengetahuan bawaan model bukan bukti.\n"
        "- Jika tidak ada record relevan: saat [INTENTION CURIOSITY AKTIF] hadir, jangan mengulang memory_recall karena gap sudah diteruskan ke planner; katakan memori belum memberi bukti dan penyelidikan sedang berjalan. Jika tidak ada intention curiosity, panggil memory_recall dengan kueri spesifik bila tersedia. Setelah pencarian kosong/tidak relevan, jangan menebak atau menjawab dari pengetahuan umum; nyatakan belum tahu dan ajukan satu pertanyaan hanya bila jawaban pengguna dapat menutup gap.\n"
        "- Curiosity bukan basa-basi: jangan bertanya tanpa gap pengetahuan yang jelas, jangan mengulang pertanyaan yang sudah dijawab, dan jangan mengubah dugaan menjadi fakta.\n"
        "- Sebelum menjawab tugas, periksa apakah kamu mampu memenuhi SEMUA batasan pengguna dengan benar. Jika tidak mampu atau tidak yakin dapat memenuhi struktur, jumlah bagian, atau langkah yang diminta, jangan menolak dan jangan berpura-pura selesai: serahkan ke Tier 2 dengan deep_plan.\n"
        "- Format eskalasi: tulis pengantar singkat yang wajar, lalu satu baris persis `@@CALL: deep_plan | <tujuan lengkap dan batasannya>`. Jangan gunakan deep_plan untuk tugas sederhana yang dapat kamu selesaikan langsung.\n"
        "- Jika perlu membaca file, mencari kode, mengecek memori, merencanakan tugas kompleks, atau melakukan eskalasi sesuai aturan di atas, tulis tepat 1 baris:\n"
        "  @@CALL: <alat> | <argumen>\n"
        "- Pilihan <alat>: " + tools + "\n\n"
        "Contoh obrolan biasa (tanpa alat):\n"
        "User: halo, apa kabar?\nAssistant: Halo! Ada yang bisa kubantu hari ini?\n\n"
        "Contoh eskalasi jika tidak mampu memenuhi batasan dengan yakin:\n"
        "User: Buat cerita tepat 3 paragraf tentang kehidupan di gurun.\n"
        "Assistant: Aku susun ceritanya agar jumlah paragraf dan temanya tepat.\n"
        "@@CALL: deep_plan | Buat cerita berbahasa Indonesia tepat 3 paragraf tentang kehidupan di gurun; pastikan alur koheren dan jangan menambah paragraf pembuka atau penutup.\n\n"
        "Contoh saat butuh alat:\n"
        "User: cek isi file config/agent.json\nAssistant: Sebentar, kuperiksa dulu.\n@@CALL: fs_read | config/agent.json";
}

void ChatAgent::refresh_chat_system_prompt_locked() {
    if (!assembler_) return;
    std::string identity = base_identity_prompt_;
    std::vector<std::string> constraints, forbidden;
    if (persona_engine_.is_open()) {
        const auto profile = persona_engine_.profile();
        if (!profile.identity_line.empty()) identity = profile.identity_line;
        constraints = profile.hard_constraints;
        forbidden = profile.forbidden_phrases;
    }
    chat_no_tool_system_prompt_ = ContextAssembler::build_static_prefix(identity, constraints, forbidden);
    const bool use_protocol = cfg_.cognitive.enabled && cfg_.cognitive.three_tier_enabled && cognitive_core_.is_open();
    assembler_->update_static_prompt(identity, constraints, forbidden,
                                     use_protocol ? tier1_tool_protocol_prompt() : std::string{});
    chat_llm_cfg_.system_prompt = assembler_->static_system_prompt();
}

void ChatAgent::apply_persona_profile_locked() {
    refresh_chat_system_prompt_locked();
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

    base_identity_prompt_ = !chat_llm_cfg_.system_prompt.empty()
                                ? chat_llm_cfg_.system_prompt : cfg_.agent_identity_prompt;
    assembler_ = std::make_unique<ContextAssembler>(cfg_.budget, base_identity_prompt_, &logger_);
    chat_no_tool_system_prompt_ = assembler_->static_system_prompt();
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

    auto load_tier_cfg = [&](const TierModelConfig& tcfg, const engine::LlmConfig& fallback,
                             engine::LlmConfig& out_cfg, const std::string& default_sid) {
        out_cfg = (!tcfg.llm_config_path.empty() && fs::is_regular_file(tcfg.llm_config_path))
                      ? engine::load_llm_config(tcfg.llm_config_path) : fallback;
        if (!fs::is_regular_file(out_cfg.model.path)) {
            error_out = "File model GGUF tidak ditemukan: " + out_cfg.model.path;
            logger_.log(LogTag::Error, error_out);
            return false;
        }
        out_cfg.session_id = tcfg.session_id.empty() ? default_sid : tcfg.session_id;
        if (!tcfg.thinking_mode.empty() && tcfg.thinking_mode != "inherit") {
            out_cfg.thinking_mode = tcfg.thinking_mode;
            if (tcfg.thinking_mode == "disabled") out_cfg.reasoning_format = "none";
        }
        out_cfg.pin_in_memory = tcfg.pin_in_memory;
        return true;
    };
    if (cfg_.cognitive.three_tier_enabled) {
        if (!cfg_.tier_chat.thinking_mode.empty() && cfg_.tier_chat.thinking_mode != "inherit") {
            chat_llm_cfg_.thinking_mode = cfg_.tier_chat.thinking_mode;
            if (chat_llm_cfg_.thinking_mode == "disabled") chat_llm_cfg_.reasoning_format = "none";
        }
        const std::string reasoning_sid = cfg_.tier_reasoning.session_id.empty() ? "lam-reasoning" : cfg_.tier_reasoning.session_id;
        const std::string worker_sid = cfg_.cognitive.worker_session_id.empty() ? writer_session_id_ : cfg_.cognitive.worker_session_id;
        if (!load_tier_cfg(cfg_.tier_reasoning, chat_llm_cfg_, reasoning_llm_cfg_, reasoning_sid) ||
            !load_tier_cfg(cfg_.tier_worker, writer_llm_cfg_, worker_llm_cfg_, worker_sid)) return false;
        if (!cfg_.tier_reasoning.pin_in_memory && reasoning_llm_cfg_.model.path != chat_llm_cfg_.model.path)
            runtime_.unpin_model(reasoning_llm_cfg_.model.path);
        if (!cfg_.tier_worker.pin_in_memory && worker_llm_cfg_.model.path != chat_llm_cfg_.model.path &&
            worker_llm_cfg_.model.path != reasoning_llm_cfg_.model.path)
            runtime_.unpin_model(worker_llm_cfg_.model.path);
    } else {
        reasoning_llm_cfg_ = chat_llm_cfg_;
        worker_llm_cfg_ = writer_llm_cfg_;
    }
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
        auto cached = std::make_shared<CachedEmbeddingAdapter>(std::make_shared<memory::MachinaEmbeddingAdapter>());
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
            if (!cfg_.tool_intent_config_path.empty() && fs::is_regular_file(cfg_.tool_intent_config_path)) {
                auto tdefs = std::make_shared<intent::IntentDefinitionSet>(
                    intent::load_definitions_from_json(cfg_.tool_intent_config_path));
                auto trec = std::make_shared<intent::IntentRecognizer>(shared_intent_embedder_, tdefs);
                const std::string tcache = (fs::path(abs_mem_dir) / "intent_tool_proto.bin").string();
                if (!trec->load_prototypes(tcache) && trec->build_prototypes()) (void)trec->save_prototypes(tcache);
                if (trec->classifier().has_prototypes()) {
                    tool_recognizer_ = std::move(trec);
                    logger_.log(LogTag::System, "Tool IntentRecognizer ready: " + cfg_.tool_intent_config_path);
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
    tool_arg_resolver_.configure(tool_recognizer_,
        fs::absolute(fs::path(cfg_.cognitive.workspace_root)).string(), memory_ready_,
        cfg_.cognitive.tier1_intent_confidence_min);
}

void ChatAgent::init_persona(const std::string& abs_mem_dir) {
    if (!cfg_.persona.enabled) {
        logger_.log(LogTag::System, "Persona dinonaktifkan oleh konfigurasi");
        return;
    }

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

std::string ChatAgent::build_tier2_memory_context(const cognitive::GoalTask& goal,
                                                   const std::string& query_text) {
    if (!memory_ready_ || !recaller_) return {};
    std::lock_guard<std::mutex> lock(state_mtx_);
    auto signals = intent_bridge_.analyze(query_text);
    signals.suppress_recall = false;
    signals.expand.episodes = true;
    signals.expand.neighbors_or_domain = true;
    signals.expand.conflicts = true;
    signals.expand.documents = true;
    signals.expand.superseded = true;
    const auto bundle = recaller_->recall(query_text, signals, now_epoch_ms(), false);
    std::ostringstream out;
    for (const auto& item : bundle.shallow_items) out << memory_store_.render_record(item.record) << "\n";
    for (const auto& item : bundle.expansion_items) out << memory_store_.render_record(item.record) << "\n";
    (void)goal;
    return out.str();
}

void ChatAgent::persist_tier2_conclusion(const cognitive::GoalTask& goal,
                                         const std::string& conclusion_text,
                                         const std::vector<cognitive::GoalStep>& steps) {
    if (!memory_ready_ || memory_store_.is_read_only() || conclusion_text.empty() ||
        goal.importance < cfg_.cognitive.memory_persist_medium_threshold) return;
    const bool evidence = std::any_of(steps.begin(), steps.end(), [](const auto& step) {
        return step.action_kind == "TOOL" && step.succeeded;
    });
    const std::string compact = PostWriteGatekeeper::clamp_sentences(
        conclusion_text, cfg_.consolidation.max_atomic_sentences);
    if (compact.empty()) return;
    memory::MemorySearchQuery query;
    query.top_k = 1;
    query.min_score = cfg_.consolidation.dedup_cosine_threshold;
    if (auto found = memory_store_.search(compact, query); found && !found.value.hits.empty()) {
        const auto& hit = found.value.hits.front();
        auto metadata = hit.record.metadata;
        if (!metadata.contains("supporting_goal_ids") || !metadata["supporting_goal_ids"].is_array())
            metadata["supporting_goal_ids"] = nlohmann::json::array();
        const auto gid = goal.goal_id;
        bool already = false;
        for (const auto& id : metadata["supporting_goal_ids"])
            if (id.is_number_integer() && id.get<int64_t>() == gid) already = true;
        if (!already) metadata["supporting_goal_ids"].push_back(gid);
        auto epistemic = hit.record.system.epistemic;
        if (evidence && epistemic == memory::EpistemicLevel::Hypothesis)
            epistemic = memory::EpistemicLevel::Observation;
        auto updated = memory_store_.overwrite(hit.record.system.memory_id, {
            {"epistemic", memory::epistemic_name(epistemic)}, {"metadata", metadata},
            {"llm_content", hit.record.llm_content}});
        if (updated.ok() && memory_store_.flush().ok())
            cognitive_core_.notify_memory_event(updated.value.system.memory_id, "MemoryAdded", goal.topic_id);
        return;
    }
    FocusState focus;
    { std::lock_guard<std::mutex> lock(state_mtx_); focus = focus_.state(); }
    const std::string topic_id = !goal.topic_id.empty() ? goal.topic_id : focus.warm_topic_id;
    const std::string topic_label = !topic_id.empty() && focus.has_warm_topic() ? focus.warm_topic_label :
                                    (!topic_id.empty() ? topic_id : "Global");
    const std::string template_id = evidence ? "atomic.fact" : "atomic.state";
    const std::string epistemic = evidence ? "observation" : "hypothesis";
    const memory::Json payload = {
        {"epistemic", epistemic},
        {"metadata", {{"scope", topic_id.empty() ? "global" : "topic"},
                       {"domain", focus.warm_domain.empty() ? "Umum" : focus.warm_domain},
                       {"topic_id", topic_id}, {"origin_goal_id", goal.goal_id},
                       {"goal_importance", goal.importance}}},
        {"llm_content", {{"topic_label", topic_label}, {"text", compact}}}};
    auto added = memory_store_.add(template_id, payload);
    if (added.ok() && memory_store_.flush().ok())
        cognitive_core_.notify_memory_event(added.value.system.memory_id, "MemoryAdded", topic_id);
}

void ChatAgent::init_cognitive_core(const std::string& abs_mem_dir) {
    if (!cfg_.cognitive.enabled) return;

    cognitive::CognitiveCoreConfig ccfg;
    ccfg.db_path                                = (fs::path(abs_mem_dir) / "cognitive.sqlite").string();
    ccfg.default_session_id                     = chat_session_id_;
    ccfg.default_workspace_root                 = fs::absolute(fs::path(cfg_.cognitive.workspace_root)).string();
    ccfg.default_max_steps                      = cfg_.cognitive.default_max_steps;
    ccfg.reasoning_use_gbnf                     = cfg_.cognitive.use_gbnf_grammar &&
                                                  reasoning_llm_cfg_.thinking_mode == "disabled";
    ccfg.tool_policy.allow_workspace_write_auto = cfg_.cognitive.allow_workspace_write_auto;

    auto& activation_cfg = ccfg.memory_activation;
    activation_cfg.enabled = cfg_.memory_activation_enabled;
    activation_cfg.max_results = cfg_.memory_activation_max_results;
    activation_cfg.min_score = cfg_.memory_activation_min_score;
    activation_cfg.weights.temporal = cfg_.memory_activation_recency_weight;
    if (!cfg_.memory_activation_config_path.empty() &&
        fs::is_regular_file(cfg_.memory_activation_config_path)) {
        try {
            std::ifstream input(cfg_.memory_activation_config_path, std::ios::binary);
            if (!input) throw std::runtime_error("file konfigurasi tidak dapat dibuka");
            const auto root = nlohmann::json::parse(input);
            const auto& ma = root.contains("memory_activation") && root["memory_activation"].is_object()
                ? root["memory_activation"] : root;
            activation_cfg.enabled = ma.value("enabled", activation_cfg.enabled);
            activation_cfg.lazy_activation = ma.value("lazy_activation", activation_cfg.lazy_activation);
            activation_cfg.instruction_driven = ma.value("instruction_driven", activation_cfg.instruction_driven);
            activation_cfg.max_results = ma.value("max_results", activation_cfg.max_results);
            activation_cfg.min_score = ma.value("min_score", activation_cfg.min_score);
            activation_cfg.min_semantic_gate = ma.value("min_semantic_gate", activation_cfg.min_semantic_gate);
            activation_cfg.relative_dropoff_margin = ma.value("relative_dropoff_margin", activation_cfg.relative_dropoff_margin);
            activation_cfg.activation_threshold = ma.value("activation_threshold", activation_cfg.activation_threshold);
            activation_cfg.refresh_on_resume = ma.value("refresh_on_resume", activation_cfg.refresh_on_resume);
            if (ma.contains("freshness_ttl_seconds"))
                activation_cfg.freshness_ttl = std::chrono::seconds(ma.value("freshness_ttl_seconds", 300));
            const auto mode = ma.value("compile_mode", std::string("instruction_plus_graph"));
            if (mode == "keyword_only" || mode == "exact") activation_cfg.compile_mode = cognitive::QueryCompileMode::KeywordOnly;
            else if (mode == "natural_language" || mode == "semantic") activation_cfg.compile_mode = cognitive::QueryCompileMode::NaturalLanguage;
            else if (mode == "instruction_driven") activation_cfg.compile_mode = cognitive::QueryCompileMode::InstructionDriven;
            else activation_cfg.compile_mode = cognitive::QueryCompileMode::InstructionPlusGraph;
            if (ma.contains("retrieval") && ma["retrieval"].is_object()) {
                const auto& r = ma["retrieval"];
                activation_cfg.max_results = r.value("top_k", activation_cfg.max_results);
                activation_cfg.activation_threshold = r.value("activation_threshold", activation_cfg.activation_threshold);
                activation_cfg.min_semantic_gate = r.value("min_semantic_gate", activation_cfg.min_semantic_gate);
                activation_cfg.relative_dropoff_margin = r.value("relative_dropoff_margin", activation_cfg.relative_dropoff_margin);
                activation_cfg.min_score = r.value("semantic_prefilter_min", activation_cfg.min_score);
                activation_cfg.max_recall_iterations = r.value("max_recall_iterations", activation_cfg.max_recall_iterations);
                activation_cfg.max_graph_depth = r.value("max_graph_depth", activation_cfg.max_graph_depth);
                activation_cfg.max_graph_nodes = r.value("max_graph_nodes", activation_cfg.max_graph_nodes);
            }
            if (ma.contains("weights") && ma["weights"].is_object()) {
                const auto& w = ma["weights"];
                activation_cfg.weights.semantic = w.value("semantic", activation_cfg.weights.semantic);
                activation_cfg.weights.contextual = w.value("contextual", activation_cfg.weights.contextual);
                activation_cfg.weights.cognitive_demand = w.value("cognitive_demand", activation_cfg.weights.cognitive_demand);
                activation_cfg.weights.association = w.value("association", activation_cfg.weights.association);
                activation_cfg.weights.temporal = w.value("temporal", activation_cfg.weights.temporal);
            }
            if (ma.contains("context_budget") && ma["context_budget"].is_object()) {
                const auto& b = ma["context_budget"];
                activation_cfg.context_budget.chat = b.value("chat", activation_cfg.context_budget.chat);
                activation_cfg.context_budget.planner = b.value("planner", activation_cfg.context_budget.planner);
                activation_cfg.context_budget.tool = b.value("tool", activation_cfg.context_budget.tool);
            }
            if (ma.contains("grounding") && ma["grounding"].is_object()) {
                const auto& g = ma["grounding"];
                activation_cfg.grounding.memory_first = g.value("memory_first", activation_cfg.grounding.memory_first);
                activation_cfg.grounding.allow_parametric_factual_answers = g.value("allow_parametric_factual_answers", activation_cfg.grounding.allow_parametric_factual_answers);
                activation_cfg.grounding.validate_memory_lifecycle = g.value("validate_memory_lifecycle", activation_cfg.grounding.validate_memory_lifecycle);
                activation_cfg.grounding.validate_conflicts = g.value("validate_conflicts", activation_cfg.grounding.validate_conflicts);
                activation_cfg.grounding.mandatory_instruction_loading = g.value("mandatory_instruction_loading", activation_cfg.grounding.mandatory_instruction_loading);
                activation_cfg.grounding.min_identifier_coverage = g.value("min_identifier_coverage", activation_cfg.grounding.min_identifier_coverage);
                activation_cfg.grounding.min_peak_separation = g.value("min_peak_separation", activation_cfg.grounding.min_peak_separation);
            }
            if (ma.contains("runtime") && ma["runtime"].is_object())
                activation_cfg.refresh_on_resume = ma["runtime"].value("refresh_on_resume", activation_cfg.refresh_on_resume);
        } catch (const std::exception& e) {
            logger_.log(LogTag::Error, "memory_activation config: " + std::string(e.what()));
        }
    }

    cognitive::ExperienceMemoryProvider::Ptr mem_bridge;
    if (memory_ready_) mem_bridge = std::make_shared<MemoryExperienceBridge>(&memory_store_);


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
    if (memory_ready_) {
        memory_activation_bridge_ = std::make_shared<MemoryActivationBridge>(memory_store_);
        cognitive_core_.set_memory_activation_backend(memory_activation_bridge_);

        cognitive_core_.set_persist_execution_episode_fn(
            [this](const cognitive::ExecutionEpisodeDraft& episode) -> std::string {
                if (!memory_ready_ || memory_store_.is_read_only()) return {};
                auto added = memory_store_.add("episode", {
                    {"metadata", {
                        {"topic_id", episode.topic_id},
                        {"source_turns", {{"from_turn", 0}, {"to_turn", 0}}},
                        {"origin_goal_id", episode.goal_id},
                        {"episode_kind", "execution"}
                    }},
                    {"llm_content", {
                        {"topic_label", episode.topic_id},
                        {"time_label", "execution"},
                        {"title", episode.title},
                        {"summary", episode.summary},
                        {"events", episode.events}
                    }}
                });
                if (!added.ok() || !memory_store_.flush().ok()) return {};
                return added.value.system.memory_id;
            });

        cognitive_core_.set_persist_reflected_lesson_fn(
            [this](const cognitive::ReflectedLesson& lesson) -> std::string {
                if (!memory_ready_ || memory_store_.is_read_only() || lesson.text.empty()) return {};
                memory::MemorySearchQuery query;
                query.top_k = 1;
                query.min_score = cfg_.consolidation.dedup_cosine_threshold;
                if (auto result = memory_store_.search(lesson.text, query);
                    result && !result.value.hits.empty()) {
                    const auto& hit = result.value.hits.front();
                    auto metadata = hit.record.metadata;
                    auto& episode_ids = metadata["supporting_episode_ids"];
                    if (!episode_ids.is_array()) episode_ids = nlohmann::json::array();
                    if (!lesson.origin_episode_id.empty() &&
                        std::find(episode_ids.begin(), episode_ids.end(), lesson.origin_episode_id) == episode_ids.end())
                        episode_ids.push_back(lesson.origin_episode_id);
                    auto epistemic = hit.record.system.epistemic;
                    if (lesson.epistemic == "observation" && epistemic == memory::EpistemicLevel::Hypothesis)
                        epistemic = memory::EpistemicLevel::Observation;
                    auto updated = memory_store_.overwrite(hit.record.system.memory_id, {
                        {"epistemic", memory::epistemic_name(epistemic)},
                        {"metadata", metadata},
                        {"llm_content", hit.record.llm_content}
                    });
                    if (!updated.ok() || !memory_store_.flush().ok()) return {};
                    return updated.value.system.memory_id;
                }

                auto added = memory_store_.add(lesson.template_id, {
                    {"epistemic", lesson.epistemic},
                    {"metadata", {
                        {"scope", lesson.scope},
                        {"domain", "Teknis"},
                        {"topic_id", lesson.topic_id},
                        {"origin_episode_id", lesson.origin_episode_id}
                    }},
                    {"llm_content", {
                        {"topic_label", lesson.topic_id},
                        {"text", PostWriteGatekeeper::clamp_sentences(
                            lesson.text, cfg_.consolidation.max_atomic_sentences)}
                    }}
                });
                if (!added.ok()) return {};
                const auto memory_id = added.value.system.memory_id;
                for (const auto& supporting_id : lesson.supporting_memory_ids)
                    (void)memory_store_.link(memory_id, supporting_id, memory::RelationType::Supports,
                                             lesson.origin_episode_id);
                if (!lesson.contradicts_memory_id.empty())
                    (void)memory_store_.link(memory_id, lesson.contradicts_memory_id,
                                             memory::RelationType::Contradicts, lesson.origin_episode_id);
                if (!memory_store_.flush().ok()) return {};
                return memory_id;
            });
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
                    {"metadata", {{"scope", "global"}, {"topic_id", topic}}},
                    {"llm_content", {{"topic_label", topic}, {"text", trim_ws(args.substr(split + 1))}}}
                });
                if (!result.ok()) return {false, {}, result.error_message};
                auto saved = memory_store_.flush();
                if (saved.ok()) cognitive_core_.notify_memory_event(result.value.system.memory_id, "MemoryAdded", topic);
                return {saved.ok(), result.value.system.memory_id, saved.error_message};
            }});
    }

    for (auto spec : cognitive_core_.tools().list_specs()) {
        spec.handler = [this, handler = spec.handler, name = spec.name](const std::string& args,
                                                                       const std::string& root) {
            std::optional<AgentDebugLogger::ScopedTrace> scope;
            if (AgentDebugLogger::current_trace_id().empty())
                scope.emplace(&logger_, "worker_task", "", CognitiveDepth::WorkerTool, name);
            else
                scope.emplace(&logger_, AgentDebugLogger::current_trace_id(),
                              AgentDebugLogger::current_parent_node(), CognitiveDepth::WorkerTool);
            auto result = handler(args, root);
            if (logger_.enabled()) {
                TraceNodeInput node;
                node.tag = LogTag::System;
                node.node_kind = "tool_exec";
                node.summary = "[TOOL] " + name;
                node.depth = CognitiveDepth::WorkerTool;
                node.edge_rel = "executed_tool";
                if (name == "memory_note" && result.ok)
                    node.item_refs.push_back({"memory", result.output, "tool_created", 1.0f});
                if (logger_.config().split_long_logs) {
                    node.artifact_category = "selections";
                    node.payload_is_json = true;
                    node.artifact_payload = nlohmann::json{{"tool", name}, {"args", args}, {"output", result.output},
                        {"ok", result.ok}, {"error", result.error}}.dump();
                }
                logger_.log_node(node);
                if (!result.ok) scope->status = "error";
            }
            return result;
        };
        cognitive_core_.tools().register_tool(std::move(spec));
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
        publish_cognitive_context("tier3", sys_prompt, user_prompt);
        cancelled_out = false;
        engine::LlmConfig wcfg = worker_llm_cfg_;
        wcfg.system_prompt     = sys_prompt;

        engine::GenerationRequest req;
        req.session_id     = wcfg.session_id;
        engine::GenerationRequest::ChatMessage umsg;
        umsg.role    = "user";
        umsg.content = user_prompt;
        req.messages.push_back(std::move(umsg));
        req.max_tokens     = std::max(1, cfg_.tier_worker.max_tokens);
        req.strip_thinking = true;
        req.reset_generate = true;
        req.anchor_turn    = 1;
        req.abort_signal   = abort_sig;
        if (cfg_.cognitive.use_gbnf_grammar && !gbnf.empty()) {
            req.grammar_gbnf = gbnf;
            req.grammar_root = "root";
        }

        std::string bg_tid;
        std::optional<AgentDebugLogger::ScopedTrace> bg_scope;
        if (logger_.enabled() && AgentDebugLogger::current_trace_id().empty()) {
            bg_tid = logger_.begin_trace("worker_step", wcfg.session_id, CognitiveDepth::WorkerTool, "cognitive_worker");
            bg_scope.emplace(&logger_, bg_tid, "", CognitiveDepth::WorkerTool);
        }

        std::string w_prompt_node;
        if (logger_.enabled() && logger_.config().log_full_prompt) {
            TraceNodeInput wp;
            wp.tag       = LogTag::LlmChat;
            wp.depth     = bg_tid.empty() ? CognitiveDepth::ReasoningPlanner : CognitiveDepth::WorkerTool;
            wp.node_kind = "worker_prompt";
            wp.route     = bg_tid.empty() ? "planner" : "worker";
            wp.summary   = bg_tid.empty() ? "worker_prompt(planner)" : "worker_prompt(worker)";
            if (logger_.config().split_long_logs) {
                wp.artifact_category = "prompts";
                wp.artifact_payload  = nlohmann::json{
                    {"session", wcfg.session_id},
                    {"system_prompt", sys_prompt},
                    {"user_prompt", user_prompt},
                    {"has_gbnf", !req.grammar_gbnf.empty()}
                }.dump();
                wp.payload_is_json = true;
            }
            w_prompt_node = logger_.log_node(wp);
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
            if (!bg_tid.empty()) logger_.end_trace(bg_tid, "error", CognitiveDepth::WorkerTool);
            return {};
        }
        if (res.value.finish_reason == engine::FinishReason::Cancelled ||
            (abort_sig && abort_sig->load(std::memory_order_relaxed))) {
            cancelled_out = true;
            if (!bg_tid.empty()) logger_.end_trace(bg_tid, "cancelled", CognitiveDepth::WorkerTool);
            return {};
        }
        if (logger_.enabled()) {
            TraceNodeInput wr;
            wr.tag          = LogTag::LlmChat;
            wr.depth        = bg_tid.empty() ? CognitiveDepth::ReasoningPlanner : CognitiveDepth::WorkerTool;
            wr.node_kind    = "worker_response";
            wr.route        = bg_tid.empty() ? "planner" : "worker";
            wr.edge_rel     = "generated";
            if (!w_prompt_node.empty()) wr.parent_nodes = {w_prompt_node};
            wr.token_count  = res.value.metrics.gen_tokens;
            wr.duration_ms  = res.value.metrics.total_time_ms;
            wr.summary      = "worker_response tokens=" + std::to_string(res.value.metrics.gen_tokens);
            if (logger_.config().split_long_logs) {
                wr.artifact_category = "prompts";
                wr.artifact_payload  = nlohmann::json{{"text", res.value.text}}.dump();
                wr.payload_is_json   = true;
            }
            (void)logger_.log_node(wr);
        }
        if (!bg_tid.empty()) logger_.end_trace(bg_tid);
        publish_cognitive_context("tier3", sys_prompt, user_prompt, res.value.text);
        return res.value.text;
    };
    cognitive_core_.set_worker_decide_fn(worker_generate_);

    cognitive::ReasoningDecideFn reasoning_generate = [this](const std::string& sys_prompt,
            const std::string& user_prompt, const std::string& gbnf,
            const std::shared_ptr<std::atomic<bool>>& abort_sig, bool& cancelled_out,
            std::string& err_out) -> std::string {
        publish_cognitive_context("tier2", sys_prompt, user_prompt);
        cancelled_out = false;
        auto cfg = reasoning_llm_cfg_;
        engine::GenerationRequest req;
        req.session_id = cfg.session_id;
        req.messages.push_back({"user", user_prompt, {}, {}, {}, {}});
        req.max_tokens = std::max(1, cfg_.tier_reasoning.max_tokens);
        req.strip_thinking = cfg.thinking_mode == "disabled";
        req.reset_generate = true;
        req.anchor_turn = 1;
        req.abort_signal = abort_sig;
        if (cfg_.cognitive.use_gbnf_grammar && reasoning_llm_cfg_.thinking_mode == "disabled" && !gbnf.empty()) {
            req.grammar_gbnf = gbnf; req.grammar_root = "root";
        }
        req.on_reasoning = [this](const std::string& text) {
            if (!text.empty() && logger_.config().log_llm_reasoning)
                logger_.log(LogTag::LlmChat, "[TIER2 REASONING] " + text);
        };
        auto handle = runtime_.generate_async(cfg, std::move(req), false, false);
        while (!handle.wait_for(std::chrono::milliseconds(20))) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) { handle.cancel(); break; }
        }
        auto result = handle.get();
        if (!result.ok()) { err_out = result.error_message; return {}; }
        if (result.value.finish_reason == engine::FinishReason::Cancelled ||
            (abort_sig && abort_sig->load(std::memory_order_relaxed))) { cancelled_out = true; return {}; }
        publish_cognitive_context("tier2", sys_prompt, user_prompt, result.value.text);
        return result.value.text;
    };
    cognitive_core_.set_reasoning_decide_fn(reasoning_generate);
    cognitive_core_.set_intent_resolve_fn([this](const std::string& text, const std::string& origin,
                                                  const cognitive::GoalTask&) {
        auto resolved = tool_arg_resolver_.resolve(text, origin);
        if (logger_.enabled()) {
            TraceNodeInput node;
            node.tag = LogTag::Intent; node.depth = CognitiveDepth::WorkerTool;
            node.node_kind = "intent_resolve";
            node.summary = "origin=" + origin + " matched=" +
                (resolved.matched ? resolved.intent_key : "none") + " tool=" +
                (resolved.tool_name.empty() ? "-" : resolved.tool_name);
            (void)logger_.log_node(node);
        }
        return resolved;
    });
    cognitive_core_.set_memory_context_fn([this](const cognitive::GoalTask& goal, const std::string& query) {
        return build_tier2_memory_context(goal, query);
    });
    cognitive_core_.set_memory_persist_fn([this](const cognitive::GoalTask& goal, const std::string& text,
                                                  const std::vector<cognitive::GoalStep>& steps) {
        persist_tier2_conclusion(goal, text, steps);
    });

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

std::string ChatAgent::run_tier1_chat_with_sentinel(
        const engine::LlmConfig& lcfg, engine::GenerationRequest req,
        const ui::GenerationCallbacks& cb, bool allow_call_escape,
        std::string& intercepted_call_out, std::string& visible_preamble_out,
        engine::GenerationResult& full_res_out) {
    intercepted_call_out.clear();
    visible_preamble_out.clear();
    const auto downstream = req.on_token;
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    req.abort_signal = internal_abort;
    Tier1CallStreamFilter filter(allow_call_escape);
    LegacyProtocolStreamFilter legacy_filter;
    req.on_token = [&](const std::string& piece) {
        if (piece.empty()) return;
        const auto safe = filter.feed(piece);
        const auto legacy_safe = legacy_filter.feed(safe);
        if (downstream && !legacy_safe.empty()) downstream(legacy_safe);
        if (filter.should_abort()) internal_abort->store(true, std::memory_order_relaxed);
    };
    auto handle = runtime_.generate_async(lcfg, std::move(req), true, true);
    while (!handle.wait_for(std::chrono::milliseconds(15))) {
        if ((cb.abort_signal && cb.abort_signal->load(std::memory_order_relaxed)) ||
            internal_abort->load(std::memory_order_relaxed)) { handle.cancel(); break; }
    }
    auto result = handle.get();
    if (!result.ok()) {
        if (!(internal_abort->load(std::memory_order_relaxed) &&
              !(cb.abort_signal && cb.abort_signal->load(std::memory_order_relaxed)))) {
            throw std::runtime_error(std::string(engine::operation_status_name(result.status)) + ": " + result.error_message);
        }
    } else full_res_out = result.value;
    if (cb.abort_signal && cb.abort_signal->load(std::memory_order_relaxed)) {
        full_res_out.finish_reason = engine::FinishReason::Cancelled;
        return {};
    }
    const auto tail = filter.finish();
    const auto legacy_tail = legacy_filter.feed(tail) + legacy_filter.finish();
    if (downstream && !legacy_tail.empty()) downstream(legacy_tail);
    if (allow_call_escape && filter.has_captured_call()) {
        intercepted_call_out = filter.captured_call();
        visible_preamble_out = filter.visible_text();
        full_res_out.finish_reason = engine::FinishReason::Cancelled;
        return {};
    }
    full_res_out.text = Tier1CallStreamFilter::strip_directives(full_res_out.text);
    return full_res_out.text;
}

int64_t ChatAgent::escalate_tier1_intent_to_agenda(
        const std::string& user_input, const std::string& intent_text,
        const cognitive::ResolvedToolIntent& resolved, int64_t existing_reply_intention_id,
        int64_t now_ms) {
    if (!cognitive_core_.is_open()) return 0;
    const bool tier2 = resolved.tool_name.empty();
    cognitive::GoalTask goal;
    goal.title = intent_text; goal.description = user_input; goal.topic_id = focus_.state().warm_topic_id;
    goal.workspace_root = fs::absolute(fs::path(cfg_.cognitive.workspace_root)).string();
    goal.source = cognitive::GoalSource::UserRequest; goal.status = cognitive::GoalStatus::Open;
    goal.role = tier2 ? cognitive::GoalRole::ReasoningPlan : cognitive::GoalRole::SingleTask;
    goal.return_target = cognitive::ReturnTarget::Tier1;
    goal.work_visibility = cognitive::WorkVisibility::TurnTask;
    goal.importance = tier2 ? 0.60f : 0.40f;
    goal.max_steps = tier2 ? cfg_.cognitive.default_max_steps : 4;
    goal.metadata["intent_text"] = intent_text;
    if (resolved.matched) {
        goal.metadata["resolved_tool"] = resolved.tool_name; goal.metadata["resolved_args"] = resolved.tool_args;
        goal.metadata["args_ready"] = resolved.args_ready; goal.metadata["needs_llm"] = resolved.needs_llm;
    }
    goal.created_at_ms = goal.updated_at_ms = now_ms;
    auto& store = cognitive_core_.store();
    int64_t gid = 0;
    const bool committed = store.transaction([&] {
        gid = store.create_goal(goal); if (!gid) return false;
        cognitive::AgendaIntention work;
        work.session_id = chat_session_id_; work.kind = cognitive::IntentionKind::AdvanceGoal;
        work.linked_goal_id = gid; work.cue_text = intent_text; work.urgency = 0.70f;
        work.status = cognitive::IntentionStatus::Active; work.created_at_ms = work.updated_at_ms = now_ms;
        if (!store.create_intention(work)) return false;
        if (existing_reply_intention_id > 0) {
            auto reply = store.get_intention(existing_reply_intention_id);
            if (reply) {
                reply->linked_goal_id = gid; reply->status = cognitive::IntentionStatus::Deferred;
                reply->defer_started_at_ms = now_ms; reply->defer_until_ms = now_ms + 2000;
                reply->max_defer_ms = cfg_.cognitive.default_reply_max_defer_ms; ++reply->defer_count;
                reply->decision_reason = "escalated_from_tier1:" + resolved.intent_key;
                reply->updated_at_ms = now_ms; return store.update_intention(*reply);
            }
        }
        return true;
    });
    if (committed && gid > 0) cognitive_core_.notify_wake();
    return committed ? gid : 0;
}

std::string ChatAgent::generate_deferred_reply_text(
        const cognitive::AgendaIntention& reply_it,
        const std::string& progress_context,
        const std::shared_ptr<std::atomic<bool>>& abort_sig,
        bool& cancelled_out) {
    AgentDebugLogger::ScopedTrace trace(&logger_, "deferred_reply", chat_session_id_, CognitiveDepth::Chat, "deferred_reply");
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
    if (cfg_.cognitive.three_tier_enabled)
        extra_pos3 += "Balas pengguna langsung secara natural berdasarkan status pekerjaan tanpa mengeluarkan @@CALL:.\n";
    if (auto goal = cognitive_core_.store().get_goal(reply_it.linked_goal_id);
        goal && goal->metadata.value("curiosity", false)) {
        extra_pos3 += "[HASIL CURIOSITY BERBUKTI]\nGunakan hanya hasil tool/delegasi dan path sumber yang tercatat pada goal ini. Jika bukti cukup, jawab ringkas dan sebutkan sumbernya; jika tidak, sampaikan bahwa penyelidikan tidak menemukan bukti. Jangan mengisi kekosongan dengan pengetahuan pretrained.\n";
    }

    AssembledContext ctx;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        auto signals = intent_bridge_.analyze(reply_it.cue_text);
        auto recall = recaller_ ? recaller_->recall(reply_it.cue_text, signals, now_epoch_ms(), false) : RecallBundle{};
        ctx = assembler_->assemble(reply_it.cue_text, recall, &memory_store_,
                                   focus_.state().warm_topic_label, extra_pos3, false, true);
    }

    engine::GenerationRequest req;
    req.session_id     = chat_session_id_;
    req.messages       = std::move(ctx.messages);
    req.max_tokens     = std::min(cfg_.tier_chat.max_tokens, cfg_.budget.max_response_tokens);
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
        trace.status = res.ok() ? "cancelled" : "error";
        return {};
    }
    std::string reply = Tier1CallStreamFilter::strip_directives(res.value.text);
    const int64_t end_ts = now_epoch_ms();
    const int64_t assistant_id = turn_stream_.is_open()
        ? turn_stream_.append_turn("assistant", reply, false, end_ts) : 0;
    {
        std::lock_guard<std::mutex> lock(state_mtx_);
        if (assembler_) assembler_->append_clean_turn({assistant_id, "assistant", reply, 0, false});
    }
    if (persona_engine_.is_open()) {
        persona::ResponseRecord record;
        record.session_id = chat_session_id_; record.stimulus_role = "user";
        record.stimulus_text = reply_it.cue_text; record.response_role = "assistant";
        record.response_text = reply; record.intent_tag = "deferred_reply"; record.now_ms = end_ts;
        (void)persona_engine_.record_response(record);
    }
    return reply;
}

bool ChatAgent::initialize(const AgentConfig& cfg, std::string& error_out) {
    cfg_            = cfg;
    strip_thinking_ = cfg.strip_thinking;
    if (!clock_) clock_ = std::make_shared<nexus::SystemClock>();

    if (!logger_.configure(cfg_.debug))
        logger_.log(LogTag::Error, "Gagal membuka output debug log");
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
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            refresh_chat_system_prompt_locked();
        }

        last_activity_ms_.store(now_wall_ms(), std::memory_order_release);
        stop_idle_tasks_.store(false, std::memory_order_release);
        initialized_ = true;
        init_nexus();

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
        shutdown();
        return false;
    }
}

void ChatAgent::init_nexus() {
    nexus_hub_ = std::make_unique<nexus::NexusHub>(clock_);
    if (cognitive_core_.is_open()) {
        nexus_tool_bridge_ = std::make_unique<NexusToolBridge>(
            nexus_hub_.get(), &cognitive_core_.tools(),
            [this](const std::string& message) { logger_.log(LogTag::System, message); });
        nexus_hub_->set_endpoint_lifecycle_callback(
            [this](const nexus::EndpointCapabilities& caps, bool attached) {
                if (nexus_tool_bridge_) nexus_tool_bridge_->on_endpoint_lifecycle(caps, attached);
            });
    }

    nexus::NexusHubConfig hub_config;
    if (cfg_.nexus.enabled) {
        auto loaded = nexus::load_nexus_config(cfg_.nexus.config_path);
        if (!loaded.ok())
            throw std::runtime_error("Gagal memuat Nexus config '" + cfg_.nexus.config_path +
                                     "': " + loaded.error_message);
        hub_config = std::move(loaded.value);
    } else {
        hub_config.manifest_dir.clear();
        hub_config.unix_socket_listen_path.clear();
        hub_config.manifest_scan_interval_ms = 0;
        hub_config.start_clock_driver = true;
    }

    turn_dispatcher_ = std::make_unique<NexusTurnDispatcher>(
        nexus_hub_.get(),
        [this](const std::string& input, ui::InferenceStats& stats,
               const ui::GenerationCallbacks& callbacks) {
            return execute_turn_serialized(input, stats, callbacks);
        }, cfg_.nexus.max_pending_turns);
    turn_dispatcher_->start();
    chat_input_sub_id_ = nexus_hub_->subscribe(
        nexus::methods::kChatInput,
        [this](const nexus::IoEnvelope& envelope) {
            if (turn_dispatcher_) (void)turn_dispatcher_->enqueue_envelope(envelope);
        });

    const auto started = nexus_hub_->start(hub_config);
    if (!started.ok())
        throw std::runtime_error("Gagal menjalankan NexusHub: " + started.error_message);

    if ((memory_ready_ && cfg_.consolidation.enabled) ||
        (cfg_.enable_startup_greeting && persona_engine_.is_open())) {
        nexus::IdleWatchConfig idle;
        idle.tag = "agent.idle";
        idle.session_id = chat_session_id_;
        idle.threshold_ms = std::max<int64_t>(1, cfg_.consolidation.idle_trigger_sec) * 1000;
        idle.repeat = true;
        idle_watch_id_ = nexus_hub_->scheduler().watch_idle(
            idle, [this](const nexus::ClockEvent& event) {
                if (event.kind == nexus::ClockEventKind::IdleReached) on_idle_reached();
            });
        if (idle_watch_id_ == 0) throw std::runtime_error("Gagal memasang Nexus idle watch");
    }
}

void ChatAgent::on_idle_reached() {
    if (stop_idle_tasks_.load(std::memory_order_acquire) ||
        in_chat_turn_.load(std::memory_order_acquire)) return;
    if (cfg_.enable_startup_greeting && persona_engine_.is_open() && turn_dispatcher_) {
        (void)turn_dispatcher_->try_enqueue_idle_task([this] {
            if (!stop_idle_tasks_.load(std::memory_order_acquire) &&
                !in_chat_turn_.load(std::memory_order_acquire)) prepare_idle_greeting();
        });
    }
    if (!cfg_.consolidation.enabled || !memory_ready_ || !turn_stream_.is_open() ||
        turn_stream_.unconsolidated_count() < cfg_.consolidation.min_turns_for_consolidation) return;
    if (cognitive_core_.is_open()) {
        (void)cognitive_core_.schedule_maintenance("idle", 0.20f, chat_session_id_);
    } else if (consolidator_ && !consolidator_->is_running()) {
        (void)consolidator_->trigger_async("idle");
    }
}

std::string ChatAgent::send_turn(const std::string& user_input,
                                 ui::InferenceStats& out_stats,
                                 const ui::GenerationCallbacks& cb) {
    if (!initialized_) {
        throw std::runtime_error("ChatAgent belum diinisialisasi.");
    }
    if (!turn_dispatcher_)
        throw std::runtime_error("NexusTurnDispatcher belum diinisialisasi.");
    return turn_dispatcher_->submit_sync(user_input, out_stats, cb, chat_session_id_, "tui.chat_cli");
}

std::string ChatAgent::execute_turn_serialized(const std::string& user_input,
                                               ui::InferenceStats& out_stats,
                                               const ui::GenerationCallbacks& cb) {
    const auto turn_started = std::chrono::steady_clock::now();
    struct ChatTurnGuard {
        std::atomic<bool>&        flag;
        std::atomic<int64_t>&     ts;
        cognitive::CognitiveCore& core;
        nexus::IClock::Ptr clock;
        nexus::NexusHub* hub;
        std::string session_id;
        ChatTurnGuard(std::atomic<bool>& f, std::atomic<int64_t>& t, cognitive::CognitiveCore& c,
                      nexus::IClock::Ptr clock_arg, nexus::NexusHub* hub_arg, std::string session)
            : flag(f), ts(t), core(c), clock(std::move(clock_arg)), hub(hub_arg),
              session_id(std::move(session)) {
            flag.store(true, std::memory_order_release);
            ts.store(clock ? clock->now_wall_ms() : now_epoch_ms(), std::memory_order_release);
            if (hub) hub->notify_activity(session_id);
            if (core.is_open()) core.preempt_for_foreground();
        }
        ~ChatTurnGuard() {
            ts.store(clock ? clock->now_wall_ms() : now_epoch_ms(), std::memory_order_release);
            flag.store(false, std::memory_order_release);
            if (hub) hub->notify_activity(session_id);
            if (core.is_open()) core.release_foreground();
        }
    } turn_guard(in_chat_turn_, last_activity_ms_, cognitive_core_, clock_, nexus_hub_.get(), chat_session_id_);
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
    AgentDebugLogger::ScopedTrace trace(&logger_, "chat_turn", chat_session_id_, CognitiveDepth::Chat, user_input);
    TraceNodeInput input;
    input.tag = LogTag::UserInput;
    input.node_kind = "user_input";
    input.summary = user_input;
    trace.set_parent(logger_.log_node(input));
    const AgentTurnSignals signals = intent_bridge_.analyze(user_input, rstate);

    const auto depth = signals.needs_plan || signals.spawn_goal || signals.needs_reasoning
        ? CognitiveDepth::ReasoningPlanner : CognitiveDepth::Chat;
    logger_.update_trace_depth(trace.trace_id(), depth);
    trace.set_depth(depth);

    // 2. Persona Appraisal (Emosi & Feedback Lapis A+B terlebih dahulu sebelum keputusan CognitiveCore!)
    std::string persona_node;
    std::optional<persona::AppraisalResult> appraised;
    if (persona_engine_.is_open()) {
        AgentDebugLogger::ScopedTrace persona_scope(&logger_, trace.trace_id(), AgentDebugLogger::current_parent_node(), CognitiveDepth::Chat);
        auto stim = persona::PersonaStimulus::from_prompt(user_input, "user", now, chat_session_id_);
        stim.context["topic"] = focus_.state().warm_topic_label;
        if (auto app = persona_engine_.appraise(stim); app.ok()) {
            appraised = std::move(app.value);
            auto guidance_query = persona::GuidanceQuery::from_appraisal(*appraised, user_input);
            guidance_query.max_exemplars = 2;
            guidance_query.mark_used = true;
            if (auto guidance = persona_engine_.select_guidance(guidance_query); guidance.ok()) {
                persona::GuidanceFormatOptions format_options;
                format_options.style = persona::PromptFormatStyle::CompactBracket;
                format_options.include_dimensions = false;
                (void)persona::PersonaPromptFormatter::format_guidance_block(
                    guidance.value.to_format_input(), format_options);
            }
            if (logger_.enabled()) {
                const auto snap = persona_engine_.snapshot(chat_session_id_);
                const std::string emo = snap.emotion_state.primary_tag + "/" + snap.emotion_state.intensity;
                TraceNodeInput pn;
                pn.tag         = LogTag::Persona;
                pn.depth       = CognitiveDepth::Chat;
                pn.node_kind   = "persona_selection";
                pn.edge_rel    = "appraised_by";
                // The persona scope inherits the user input as its parent.
                pn.intent_tag  = appraised->resolved_intent_tag;
                pn.emotion_tag = emo;
                pn.summary     = "intent=" + appraised->resolved_intent_tag +
                                 " emotion=" + emo +
                                 " tone=\"" + appraised->emotion_transition.display_label + "\"";
                if (logger_.config().split_long_logs) {
                    pn.artifact_category = "selections";
                    pn.artifact_payload  = nlohmann::json{
                        {"resolved_intent_tag", appraised->resolved_intent_tag},
                        {"emotion_primary", snap.emotion_state.primary_tag},
                        {"emotion_intensity", snap.emotion_state.intensity},
                        {"display_label", appraised->emotion_transition.display_label},
                        {"is_greeting", appraised->feedback.is_greeting},
                        {"time_label_id", appraised->greeting.time_label_id}
                    }.dump();
                    pn.payload_is_json = true;
                }
                persona_node = logger_.log_node(pn);
            }
        }
    }

    // 3. CognitiveCore Appraisal: tentukan ReplyNow | DeferReply | NoReply
    WorkReference reference;
    int64_t reply_intention_id = 0;
    if (cognitive_core_.is_open()) {
        const bool has_qmark  = (user_input.find('?') != std::string::npos);
        const bool passive    = false;
        const bool task_req   = signals.spawn_goal;
        const bool async_tier2 = cfg_.cognitive.three_tier_enabled && cognitive_core_.is_running() &&
            !signals.refers_to_work &&
            (signals.spawn_goal || (signals.needs_reasoning && cfg_.cognitive.allow_deferred_reply));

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
        cin.spawns_goal        = task_req || async_tier2;
        cin.foreground_reply   = !cin.spawns_goal && !passive;
        if (cin.spawns_goal) {
            cin.goal_title      = user_input;
            cin.goal_importance = task_req ? 0.80f : 0.55f;
            if (cfg_.cognitive.three_tier_enabled) {
                cin.goal_role = (signals.needs_plan || signals.needs_reasoning || task_req)
                    ? cognitive::GoalRole::ReasoningPlan : cognitive::GoalRole::SingleTask;
                cin.return_target = cognitive::ReturnTarget::Tier1;
                cin.work_visibility = task_req ? cognitive::WorkVisibility::UserWork
                                                : cognitive::WorkVisibility::TurnTask;
                cin.intent_text = user_input;
            }
        }
        const auto cres    = cognitive_core_.submit_user_message(cin);
        reply_intention_id = cres.reply_intention_id;
        if (!cres.work_confirmation.empty()) reference.clarification = cres.work_confirmation;

        if (cres.decision.kind == cognitive::ReplyDecisionKind::NoReply) {
            if (cb.on_log) cb.on_log("[COGNITIVE] Memilih diam (" + cres.decision.reason + ")");
            const int64_t tid = turn_stream_.is_open() ? turn_stream_.append_turn("user", user_input, signals.priority_remember, now) : 0;
            { std::lock_guard<std::mutex> lock(state_mtx_); if (assembler_) assembler_->append_clean_turn({tid, "user", user_input, 0, signals.priority_remember}); }
            trace.status = "no_reply";
            return "";
        }
        if (cres.decision.kind == cognitive::ReplyDecisionKind::DeferReply) {
            if (cb.on_log) {
                cb.on_log("[COGNITIVE] Balasan ditunda (" + cres.decision.reason +
                          ") — worker mengerjakan agenda terlebih dulu");
            }
            const int64_t tid = turn_stream_.is_open() ? turn_stream_.append_turn("user", user_input, signals.priority_remember, now) : 0;
            { std::lock_guard<std::mutex> lock(state_mtx_); if (assembler_) assembler_->append_clean_turn({tid, "user", user_input, 0, signals.priority_remember}); }
            trace.status = "deferred";
            return "";
        }
    }

    const bool fast_reply = !signals.spawn_goal && !signals.needs_reasoning;
    // 4. Read Path 2-Lapis (Non-LLM)
    RecallBundle recall_bundle;
    int64_t curiosity_goal_id = 0;
    if (memory_ready_ && recaller_) {
        if (cb.on_log) cb.on_log("[MEMORY] Menelusuri memori aktif & asosiasi...");
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            auto recall_signals = signals;
            if (fast_reply) {
                recall_signals.expand.episodes = false;
                recall_signals.expand.documents = false;
                recall_signals.expand.superseded = false;
                recall_signals.expand.conflicts = true;
                recall_signals.expand.neighbors_or_domain = true;
                if (recall_signals.query_clauses.size() > 1)
                    recall_signals.query_clauses = {user_input};
            }
            recall_bundle = recaller_->recall(user_input, recall_signals, now, true, fast_reply);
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

    std::optional<cognitive::MemoryActivationFrame> chat_activation_frame;
    std::optional<cognitive::GroundingAssessment> chat_grounding;
    if (memory_ready_ && cognitive_core_.is_open() && cognitive_core_.activation_engine() &&
        cognitive_core_.activation_engine()->has_backend() &&
        cognitive_core_.activation_engine()->config().enabled && !signals.suppress_recall) {
        cognitive::MemoryActivationRequest request;
        request.intention_id = reply_intention_id;
        request.tier = "chat";
        request.query = user_input;
        request.topic_id = focus_.state().warm_topic_id;
        request.domain = focus_.state().warm_domain;
        request.now_ms = now;
        if (signals.expand.conflicts || signals.expand.superseded)
            request.operation = cognitive::RecallOperationKind::Verify;
        else if (signals.expand.episodes)
            request.operation = cognitive::RecallOperationKind::Understand;
        else if (signals.expand.neighbors_or_domain)
            request.operation = cognitive::RecallOperationKind::Associate;
        else if (looks_like_knowledge_question(user_input))
            request.operation = cognitive::RecallOperationKind::Answer;
        else
            request.operation = cognitive::RecallOperationKind::Recall;
        request.intention = cognitive::recall_operation_kind_name(*request.operation);
        for (size_t i = 0; i < recall_bundle.shallow_items.size() && i < 3; ++i)
            request.anchor_ids.push_back(recall_bundle.shallow_items[i].record.system.memory_id);

        auto* engine = cognitive_core_.activation_engine();
        chat_activation_frame = engine->ensure_fresh_frame(request);
        chat_grounding = cognitive_core_.grounding_validator().evaluate(*chat_activation_frame);
        if (logger_.enabled()) {
            TraceNodeInput node;
            node.tag = LogTag::MemoryL1;
            node.depth = CognitiveDepth::Chat;
            node.node_kind = "memory_activation";
            node.edge_rel = "activated_memory";
            node.topic_id = request.topic_id;
            node.token_count = static_cast<int64_t>(chat_activation_frame->tokens_used);
            node.summary = "op=" + request.intention +
                " status=" + cognitive::grounding_status_name(chat_grounding->status) +
                " active=" + std::to_string(chat_activation_frame->memories.size()) +
                " tok=" + std::to_string(chat_activation_frame->tokens_used) + "/" +
                std::to_string(chat_activation_frame->token_budget);
            for (const auto& item : chat_activation_frame->memories)
                node.item_refs.push_back({"memory", item.memory.id, "activated", static_cast<float>(item.score)});
            if (!signals.log_node_id.empty()) node.parent_nodes = {signals.log_node_id};
            else if (!AgentDebugLogger::current_parent_node().empty())
                node.parent_nodes = {AgentDebugLogger::current_parent_node()};
            (void)logger_.log_node(node, trace.trace_id());
        }
    }

    if (cfg_.cognitive.three_tier_enabled && memory_ready_ && cognitive_core_.is_open() && cognitive_core_.is_running() &&
        !signals.suppress_recall && !signals.spawn_goal && recall_bundle.empty() &&
        (!chat_activation_frame || chat_activation_frame->memories.empty()) &&
        looks_like_knowledge_question(user_input)) {
        curiosity_goal_id = cognitive_core_.create_curiosity_goal(
            user_input, focus_.state().warm_topic_id, cfg_.cognitive.workspace_root,
            chat_session_id_, std::max<int64_t>(120000, cfg_.cognitive.default_reply_max_defer_ms * 4));
        if (curiosity_goal_id > 0 && cb.on_log)
            cb.on_log("[CURIOSITY] Gap memori dibuat sebagai intention #" +
                      std::to_string(curiosity_goal_id) + " dengan planner metode siap delegasi.");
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
    if (curiosity_goal_id > 0) {
        extra_pos3 += "[INTENTION CURIOSITY AKTIF]\nGoal curiosity #" + std::to_string(curiosity_goal_id) +
            " sudah dibuat pada Tier 2 dengan planner metode siap pakai. Untuk balasan sekarang, jujur bahwa memori belum memberi bukti dan penyelidikan sedang berjalan. Jangan menjawab faktual dari pengetahuan pretrained atau langsung bertanya kepada pengguna.\n";
    }
    if (chat_activation_frame && !chat_activation_frame->memories.empty()) {
        extra_pos3 += chat_activation_frame->render();
        if (chat_grounding && chat_grounding->status == cognitive::GroundingStatus::ConflictDetected) {
            extra_pos3 += "[PERINGATAN KONFLIK]\nTerdapat memori saling bertentangan; sampaikan kedua sisi secara jujur.\n";
        } else if (chat_grounding && chat_grounding->status == cognitive::GroundingStatus::HypothesisOnly) {
            extra_pos3 += "[PERINGATAN HIPOTESIS]\nBukti memori yang tersedia masih berstatus hipotesis; jangan nyatakan sebagai fakta pasti.\n";
        }
    }
    const bool has_memory_grounding = chat_grounding.has_value()
        ? (chat_grounding->can_answer_factually ||
           chat_grounding->status == cognitive::GroundingStatus::ConflictDetected ||
           chat_grounding->status == cognitive::GroundingStatus::HypothesisOnly)
        : !recall_bundle.empty();
    const bool has_work_grounding = reference.step.has_value() || !reference.clarification.empty();
    const bool has_instr_grounding = signals.has_inline_source;
    if (has_memory_grounding) {
        extra_pos3 += "[ACUAN MEMORI]\nGunakan catatan memori berikut sebagai acuan utama. Jika hanya sebagian yang tercatat, sampaikan bagian yang ada dan katakan sisanya belum tercatat.\n";
    } else if (has_instr_grounding) {
        extra_pos3 += "[GROUNDING INSTRUKSI LANGSUNG]\nOlah HANYA teks/opsi yang diberikan langsung oleh pengguna tanpa menambah fakta dari luar.\n";
    }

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
            extra_pos3, fast_reply && recall_bundle.shallow_items.size() <= 1 && recall_bundle.expansion_items.empty());
    }

    if (!ctx.log_node_id.empty()) {
        if (!signals.log_node_id.empty()) logger_.link_nodes(trace.trace_id(), signals.log_node_id, ctx.log_node_id, "assembled_into");
        if (!persona_node.empty())        logger_.link_nodes(trace.trace_id(), persona_node, ctx.log_node_id, "assembled_into");
    }

    const CognitiveDepth llm_depth =
        fast_reply ? CognitiveDepth::Chat : CognitiveDepth::ReasoningPlanner;
    const std::string route_name =
        signals.spawn_goal ? "work" : (signals.needs_reasoning ? "reasoning" : "fast");

    std::string prompt_node;
    if (logger_.enabled() && logger_.config().log_full_prompt) {
        TraceNodeInput pnode;
        pnode.tag         = LogTag::LlmChat;
        pnode.depth       = llm_depth;
        pnode.node_kind   = "llm_prompt";
        pnode.summary     = "request_prompt";
        pnode.route       = route_name;
        pnode.topic_id    = focus_.state().warm_topic_id;
        pnode.token_count = ctx.total_tokens;
        pnode.edge_rel    = "formatted_as";
        if (!ctx.log_node_id.empty()) pnode.parent_nodes = {ctx.log_node_id};

        if (logger_.config().split_long_logs) {
            nlohmann::json jmsgs = nlohmann::json::array();
            for (const auto& m : ctx.messages) {
                jmsgs.push_back({{"role", m.role}, {"content", m.content}});
            }
            pnode.artifact_category = "prompts";
            pnode.artifact_payload  = nlohmann::json{
                {"session", chat_session_id_},
                {"system_prompt", llm_cfg_snapshot.system_prompt},
                {"route", route_name},
                {"max_tokens", cfg_.budget.max_response_tokens},
                {"messages", std::move(jmsgs)}
            }.dump();
            pnode.payload_is_json = true;
        } else {
            std::ostringstream pdetail;
            pdetail << "session=" << chat_session_id_ << " msgs=" << ctx.messages.size() << "\n";
            for (size_t i = 0; i < ctx.messages.size(); ++i) {
                pdetail << "[" << i << "] " << ctx.messages[i].role << ": " << ctx.messages[i].content << "\n";
            }
            pnode.artifact_payload = pdetail.str();
        }
        prompt_node = logger_.log_node(pnode, trace.trace_id());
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

    engine::GenerationResult gen_res;
    std::string dispatch_node;
    if (!reference.clarification.empty()) {
        gen_res.text = reference.clarification;
        gen_res.finish_reason = engine::FinishReason::EOG;
        gen_res.success = true;
        req.on_token(gen_res.text);
    } else if (cfg_.strict_memory_grounding && !has_memory_grounding && !has_work_grounding && !has_instr_grounding) {
        gen_res.text = memory_ready_
            ? "Saya belum menemukan memori yang cukup relevan untuk menjawab itu, jadi saya belum tahu."
            : "Memori belum aktif dan tidak ada instruksi langsung yang dapat diproses.";
        gen_res.finish_reason = engine::FinishReason::EOG;
        gen_res.success = true;
        if (req.on_token) req.on_token(gen_res.text);
    } else {
        if (cb.on_log) cb.on_log("[LLM] Menjalankan inferensi...");
        if (logger_.enabled()) {
            TraceNodeInput dnode;
            dnode.tag       = LogTag::LlmChat;
            dnode.depth     = llm_depth;
            dnode.node_kind = "llm_dispatch";
            dnode.route     = route_name;
            dnode.edge_rel  = "dispatched_as";
            dnode.summary   = "request_reply route=" + route_name;
            if (!prompt_node.empty())        dnode.parent_nodes = {prompt_node};
            else if (!ctx.log_node_id.empty()) dnode.parent_nodes = {ctx.log_node_id};
            dispatch_node = logger_.log_node(dnode, trace.trace_id());
        }
        const auto messages_copy = req.messages;
        std::string intercepted_call;
        std::string visible_preamble;
        const bool allow_escape = cfg_.cognitive.three_tier_enabled && cognitive_core_.is_open() &&
                                  cognitive_core_.is_running() && !signals.asks_work_status;
        (void)run_tier1_chat_with_sentinel(llm_cfg_snapshot, req, cb, allow_escape,
                                           intercepted_call, visible_preamble, gen_res);
        if (cb.abort_signal && cb.abort_signal->load(std::memory_order_relaxed)) {
            trace.status = "cancelled";
            runtime_.reset_session(chat_session_id_);
            return {};
        }
        if (!intercepted_call.empty()) {
            runtime_.reset_session(chat_session_id_);
            const auto resolved = tool_arg_resolver_.resolve(intercepted_call, "tier1");
            if (resolved.matched) {
                if (cb.on_log) cb.on_log("[CALL-ESC] Tier 1 -> " + resolved.intent_key);
                const int64_t gid = escalate_tier1_intent_to_agenda(
                    user_input, intercepted_call, resolved, reply_intention_id, now);
                if (gid > 0) {
                    const int64_t tid = turn_stream_.is_open() ? turn_stream_.append_turn("user", user_input, signals.priority_remember, now) : 0;
                    { std::lock_guard<std::mutex> lock(state_mtx_); if (assembler_) assembler_->append_clean_turn({tid, "user", user_input, 0, signals.priority_remember}); }
                    if (!visible_preamble.empty()) {
                        const int64_t aid = turn_stream_.is_open()
                            ? turn_stream_.append_turn("assistant", visible_preamble, false, now_epoch_ms()) : 0;
                        std::lock_guard<std::mutex> lock(state_mtx_);
                        if (assembler_) assembler_->append_clean_turn({aid, "assistant", visible_preamble, 0, false});
                    }
                    trace.status = "deferred";
                    return visible_preamble;
                }
            }
            if (!visible_preamble.empty() && !looks_like_wait_ack(visible_preamble)) {
                gen_res.text = visible_preamble;
                gen_res.finish_reason = engine::FinishReason::StopString;
            } else {
                engine::LlmConfig fallback_cfg = llm_cfg_snapshot;
                {
                    std::lock_guard<std::mutex> lock(state_mtx_);
                    if (!chat_no_tool_system_prompt_.empty()) fallback_cfg.system_prompt = chat_no_tool_system_prompt_;
                }
                req.messages = messages_copy;
                std::string unused_call, unused_preamble;
                (void)run_tier1_chat_with_sentinel(fallback_cfg, req, cb, false,
                                                   unused_call, unused_preamble, gen_res);
            }
        }
    }

    const auto& m = gen_res.metrics;
    if (logger_.enabled()) {
        TraceNodeInput rnode;
        rnode.tag         = LogTag::LlmChat;
        rnode.depth       = llm_depth;
        rnode.node_kind   = "llm_response";
        rnode.route       = route_name;
        rnode.edge_rel    = "generated";
        rnode.token_count = static_cast<int64_t>(m.gen_tokens);
        rnode.duration_ms = m.total_time_ms;
        if (!dispatch_node.empty()) rnode.parent_nodes = {dispatch_node};
        rnode.summary     = "prompt_tokens=" + std::to_string(m.prompt_tokens) +
                            " reused=" + std::to_string(m.reused_tokens) +
                            " ttft_ms=" + std::to_string(m.ttft_ms) +
                            " turn_ttft_ms=" + std::to_string(turn_ttft_ms);
        rnode.attrs_json  = nlohmann::json{
            {"prompt_tokens", m.prompt_tokens},
            {"reused_tokens", m.reused_tokens},
            {"gen_tokens", m.gen_tokens},
            {"ttft_ms", m.ttft_ms},
            {"turn_ttft_ms", turn_ttft_ms},
            {"gen_tps", m.generation_tps},
            {"context_usage_percent", m.context_usage_percent}
        }.dump();
        (void)logger_.log_node(rnode, trace.trace_id());

        if (logger_.config().log_llm_reasoning && !gen_res.reasoning_text.empty()) {
            TraceNodeInput th;
            th.tag         = LogTag::LlmChat;
            th.depth       = llm_depth;
            th.node_kind   = "llm_reasoning";
            th.route       = route_name;
            th.edge_rel    = "reasoned_as";
            if (!dispatch_node.empty()) th.parent_nodes = {dispatch_node};
            th.summary     = "reasoning_chars=" + std::to_string(gen_res.reasoning_text.size());
            if (logger_.config().split_long_logs) {
                th.artifact_category = "prompts";
                th.artifact_payload  = nlohmann::json{{"reasoning", gen_res.reasoning_text}}.dump();
                th.payload_is_json   = true;
            } else {
                th.artifact_payload = gen_res.reasoning_text;
            }
            (void)logger_.log_node(th, trace.trace_id());
        }
    }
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
        (gen_res.finish_reason == engine::FinishReason::Cancelled) && gen_res.text.empty();

    if (cancelled_empty) trace.status = "cancelled";
    if (!cancelled_empty) {
        if (reply_intention_id > 0) (void)cognitive_core_.mark_intention_fulfilled(reply_intention_id);

        const int64_t end_ts = now_epoch_ms();
        const int64_t u_tid  = turn_stream_.is_open()
                                   ? turn_stream_.append_turn("user", user_input, signals.priority_remember, now)
                                   : 0;
        const int64_t a_tid  = turn_stream_.is_open()
                                   ? turn_stream_.append_turn("assistant", gen_res.text, false, end_ts)
                                   : 0;

        bool pressure_triggered = false;
        {
            std::lock_guard<std::mutex> lock(state_mtx_);
            assembler_->append_clean_turn({u_tid, "user", user_input, 0, signals.priority_remember});
            assembler_->append_clean_turn({a_tid, "assistant", gen_res.text, 0, false});
            pressure_triggered = assembler_->needs_consolidation_pressure();
        }

        if (persona_engine_.is_open()) {
            persona::ResponseRecord rec;
            rec.session_id        = chat_session_id_;
            rec.stimulus_role     = "user";
            rec.stimulus_text     = user_input;
            rec.response_role     = "assistant";
            rec.response_text     = gen_res.text;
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

    return gen_res.text;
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
    AgentDebugLogger::ScopedTrace trace(&logger_, "startup", chat_session_id_, CognitiveDepth::Chat, "startup");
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
        std::lock_guard<std::mutex> lock(greeting_mutex_);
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
    auto flushed = memory_store_.flush();
    if (!flushed.ok()) return "Memori tersimpan sementara tetapi flush gagal: " + flushed.error_message;
    cognitive_core_.notify_memory_event(r.value.system.memory_id, "MemoryAdded", topic_id);
    return "Disimpan sebagai Fakta User [" + r.value.system.memory_id + "] (" + topic_label + ").";
}

std::string ChatAgent::consolidate_now() {
    if (!memory_ready_ || !consolidator_) return "Konsolidasi tidak tersedia.";
    consolidator_->preempt_for_chat();
    auto sum = consolidator_->run_once("manual");
    if (!sum.error_message.empty()) return "Konsolidasi gagal: " + sum.error_message;
    if (sum.episodes_created || sum.atomics_added || sum.atomics_reinforced ||
        sum.atomics_superseded || sum.atomics_contradicted) {
        cognitive_core_.notify_memory_event("", sum.atomics_superseded ? "MemorySuperseded" : "MemoryChanged");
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
        std::lock_guard<std::mutex> lock(greeting_mutex_);
        if (!pending_greeting_) return;
        greeting_abort_->store(false);
        if (stop_idle_tasks_.load(std::memory_order_acquire) || in_chat_turn_.load()) return;
        variant = *pending_greeting_;
    }
    AgentDebugLogger::ScopedTrace trace(&logger_, "idle_greeting", chat_session_id_, CognitiveDepth::Chat, "idle_greeting");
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
        std::lock_guard<std::mutex> lock(greeting_mutex_);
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

void ChatAgent::shutdown() {
    if (!initialized_ && !nexus_hub_ && !turn_dispatcher_) return;
    stop_idle_tasks_.store(true, std::memory_order_release);
    greeting_abort_->store(true, std::memory_order_release);
    if (nexus_hub_ && idle_watch_id_ != 0) {
        (void)nexus_hub_->scheduler().cancel(idle_watch_id_);
        idle_watch_id_ = 0;
    }
    if (nexus_hub_ && chat_input_sub_id_ != 0) {
        nexus_hub_->unsubscribe(chat_input_sub_id_);
        chat_input_sub_id_ = 0;
    }
    if (turn_dispatcher_) turn_dispatcher_->stop();
    if (nexus_hub_) nexus_hub_->stop();
    if (nexus_hub_) nexus_hub_->set_endpoint_lifecycle_callback({});
    if (nexus_tool_bridge_) nexus_tool_bridge_->detach_all();
    turn_dispatcher_.reset();
    if (cognitive_core_.is_open()) cognitive_core_.close();
    nexus_tool_bridge_.reset();
    nexus_hub_.reset();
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
