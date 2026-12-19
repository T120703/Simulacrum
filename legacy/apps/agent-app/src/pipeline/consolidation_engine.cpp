#include "agent/pipeline/consolidation_engine.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::agent {

ConsolidationEngine::ConsolidationEngine(const ConsolidationConfig& cfg,
                                         memory::MemoryStore* store,
                                         TurnStreamStore* turn_stream,
                                         AgentDebugLogger* logger)
    : cfg_(cfg),
      store_(store),
      turn_stream_(turn_stream),
      logger_(logger),
      gatekeeper_(cfg) {}

ConsolidationEngine::~ConsolidationEngine() {
    shutdown();
}

std::string ConsolidationEngine::step1_system_prompt() {
    return
        "Kamu adalah penulis Episode LAM v2. Tugasmu memilah potongan percakapan menjadi 1 atau lebih blok EPISODE.\n"
        "Buang basa-basi murni (tulis SKIP jika tidak ada substansi).\n"
        "Gunakan HANYA format Blok Teks Terstruktur Pilihan A berikut:\n\n"
        "EPISODE\n"
        "TOPIC: <Domain>/<NamaTopik>\n"
        "TURNS: <mulai>-<akhir>\n"
        "TITLE: <judul singkat>\n"
        "SUMMARY: <ringkasan 1-2 kalimat>\n"
        "EVENTS:\n"
        "- <poin kejadian 1>\n"
        "- <poin kejadian 2>\n"
        "EXTRACT: yes\n\n"
        "Contoh output valid:\n"
        "EPISODE\n"
        "TOPIC: Proyek/LAM\n"
        "TURNS: 1-2\n"
        "TITLE: Pilihan database memori\n"
        "SUMMARY: User menetapkan SQLite untuk penyimpanan episode memori.\n"
        "EVENTS:\n"
        "- Menetapkan SQLite sebagai penyimpanan utama\n"
        "EXTRACT: yes\n\n"
        "PENTING: Giliran bertanda [!INGAT] WAJIB masuk ke EPISODE dengan EXTRACT: yes.";
}

std::string ConsolidationEngine::step2_system_prompt() {
    return
        "Kamu adalah penulis AtomicMemory LAM v2 (Compare-then-Decide).\n"
        "Bandingkan 1 Episode baru dengan kandidat memori aktif lama bernomor #1..#K.\n"
        "Gunakan HANYA 5 aksi baku (format Pilihan A):\n"
        "ACTION: ADD | REINFORCE #k | SUPERSEDE #k | CONTRADICT #k | NONE\n"
        "SCOPE: topic | global\n"
        "KIND: decision | preference | fact | state | procedure\n"
        "EPISTEMIC: user_fact | observation | hypothesis\n"
        "TEXT: <1-2 kalimat padat, jelas, berdiri sendiri>\n"
        "ENTITIES: <entitas1, entitas2>\n"
        "LINK: <related_to #k / depends_on #k / supports #k> (opsional)\n"
        "---\n"
        "Contoh output valid:\n"
        "ACTION: ADD\n"
        "SCOPE: topic\n"
        "KIND: decision\n"
        "EPISTEMIC: user_fact\n"
        "TEXT: Proyek LAM memakai SQLite untuk penyimpanan memori.\n"
        "ENTITIES: LAM, SQLite\n\n"
        "PENTING: Jangan buat nomor #k di luar daftar kandidat. Jika ada giliran [!INGAT], WAJIB hasilkan minimal 1 aksi selain NONE.";
}

std::string ConsolidationEngine::kind_to_template_id(const std::string& kind) {
    if (kind == "decision")   return "atomic.decision";
    if (kind == "preference") return "atomic.preference";
    if (kind == "state")      return "atomic.state";
    if (kind == "procedure")  return "atomic.procedure";
    if (kind == "doc_anchor") return "atomic.doc_anchor";
    return "atomic.fact";
}

std::string ConsolidationEngine::today_iso_date() {
    const std::time_t tt = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm_local{};
#if defined(_WIN32)
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::put_time(&tm_local, "%Y-%m-%d");
    return oss.str();
}

void ConsolidationEngine::attach_runtime(engine::Runtime* runtime,
                                         const engine::LlmConfig& writer_llm_cfg,
                                         const std::string& writer_session_id) {
    engine::LlmConfig cfg_copy = writer_llm_cfg;
    cfg_copy.session_id       = writer_session_id;
    cfg_copy.thinking_mode    = "disabled";
    cfg_copy.reasoning_format = "none";

    writer_fn_ = [runtime, cfg_copy, writer_session_id](
                     const std::string& sys_prompt,
                     const std::string& user_prompt,
                     const std::shared_ptr<std::atomic<bool>>& abort_sig,
                     bool& cancelled_out,
                     std::string& error_out) -> std::string {
        cancelled_out = false;
        if (!runtime) {
            error_out = "Runtime null pada ConsolidationEngine";
            return {};
        }

        engine::LlmConfig call_cfg = cfg_copy;
        call_cfg.system_prompt = sys_prompt;

        engine::GenerationRequest req;
        req.session_id     = writer_session_id;
        engine::GenerationRequest::ChatMessage user_msg;
        user_msg.role    = "user";
        user_msg.content = user_prompt;
        req.messages.push_back(std::move(user_msg));
        req.grammar_root = "root";
        req.grammar_gbnf = sys_prompt == step1_system_prompt()
            ? R"(root ::= ("SKIP" | episode ("\n" episode)*) "\n"?
episode ::= "EPISODE\nTOPIC: " name "/" line "\nTURNS: " num "-" num "\nTITLE: " line "\nSUMMARY: " line "\nEVENTS:\n- " line ("\n- " line)* "\nEXTRACT: " ("yes" | "no")
name ::= [^/\r\n]+
line ::= [^\r\n]+
num ::= [0-9]+
)"
            : R"(root ::= ("ACTION: NONE" | op ("\n---\n" op)*) "\n"?
op ::= "ACTION: " action "\nSCOPE: " ("topic" | "global") "\nKIND: " ("decision" | "preference" | "fact" | "state" | "procedure") "\nEPISTEMIC: " ("user_fact" | "observation" | "hypothesis") "\nTEXT: " line "\nENTITIES:" (" " line)? ("\nLINK: " ("related_to" | "depends_on" | "supports") " " ref)?
action ::= "ADD" | "REINFORCE " ref (" PROMOTE")? | ("SUPERSEDE " | "CONTRADICT ") ref
ref ::= "#" [1-9] [0-9]*
line ::= [^\r\n]+
)";
        req.max_tokens     = 512;
        req.strip_thinking = true;
        // Strategi Single-Turn LAM v2 Bab 8: Prefix Statis aturan Pilihan A tetap di-cache KV
        // via anchor_turn=1, setiap tugas konsolidasi berjalan Clean Slate!
        req.reset_generate = true;
        req.anchor_turn    = 1;
        req.abort_signal   = abort_sig;

        auto handle = runtime->generate_async(call_cfg, std::move(req), false, false);
        while (!handle.wait_for(std::chrono::milliseconds(20))) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
                handle.cancel();
                break;
            }
        }
        auto res = handle.get();
        if (!res.ok()) {
            error_out = res.error_message;
            return {};
        }
        if (res.value.finish_reason == engine::FinishReason::Cancelled ||
            (abort_sig && abort_sig->load(std::memory_order_relaxed))) {
            cancelled_out = true;
            return {};
        }
        return res.value.text;
    };
}

void ConsolidationEngine::set_writer_fn(WriterLlmFn fn) {
    writer_fn_ = std::move(fn);
}

std::string ConsolidationEngine::build_step1_user_prompt(const std::vector<WorkingTurn>& turns) const {
    std::ostringstream oss;
    oss << "DOMAIN TERSEDIA: ";
    for (size_t i = 0; i < cfg_.domains.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << cfg_.domains[i];
    }
    oss << "\n\nPOTONGAN PERCAKAPAN:\n";
    for (const auto& t : turns) {
        oss << "[" << t.turn_id << "] " << (t.role == "user" ? "User" : "Assistant");
        if (t.priority_marked) oss << " [!INGAT]";
        oss << ": " << t.content << "\n";
    }
    return oss.str();
}

std::string ConsolidationEngine::build_step2_user_prompt(
        const ParsedEpisodeDraft& ep,
        const std::vector<WorkingTurn>& ep_turns,
        const std::vector<memory::MemoryRecord>& candidates,
        const std::string& retry_hint) const {
    std::ostringstream oss;
    oss << "EPISODE BARU:\n"
        << "TOPIC: " << ep.topic_label << "\n"
        << "TITLE: " << ep.title << "\n"
        << "SUMMARY: " << ep.summary << "\n";
    if (!ep.events.empty()) {
        oss << "EVENTS:\n";
        for (const auto& ev : ep.events) oss << "- " << ev << "\n";
    }

    bool has_prio = false;
    for (const auto& t : ep_turns) {
        if (t.priority_marked) {
            if (!has_prio) { oss << "\nGILIRAN PRIORITAS [!INGAT]:\n"; has_prio = true; }
            oss << "[" << t.turn_id << "] " << t.content << "\n";
        }
    }

    oss << "\nKANDIDAT MEMORI AKTIF LAMA:\n";
    if (candidates.empty()) {
        oss << "(tidak ada kandidat lama)\n";
    } else {
        for (size_t i = 0; i < candidates.size(); ++i) {
            const auto& c = candidates[i];
            oss << "#" << (i + 1) << " [" << c.system.storage_group
                << " | " << memory::epistemic_name(c.system.epistemic) << "] "
                << (c.llm_content.contains("text") ? c.llm_content["text"].get<std::string>() : "")
                << "\n";
        }
    }

    if (!retry_hint.empty()) {
        oss << "\nKOREKSI SISTEM (WAJIB DIPATUHI): " << retry_hint << "\n";
    }
    return oss.str();
}

ConsolidationSummary ConsolidationEngine::execute_batch_locked(
        const std::string& trigger_reason,
        const std::shared_ptr<std::atomic<bool>>& abort_sig) {
    ConsolidationSummary sum;
    if (!cfg_.enabled || !store_ || !store_->is_open() || store_->is_read_only() ||
        !turn_stream_ || !turn_stream_->is_open() || !writer_fn_) {
        sum.error_message = "ConsolidationEngine belum siap atau nonaktif";
        return sum;
    }

    auto turns = turn_stream_->get_unconsolidated_turns(cfg_.max_turns_per_batch);
    if (turns.empty()) {
        sum.completed = true;
        return sum;
    }

    AgentDebugLogger::ScopedTrace trace(logger_, "consolidation", "", CognitiveDepth::WorkerTool, trigger_reason);
    auto log_step = [&](const std::string& kind, const std::string& relation, const std::string& summary, const std::string& payload,
                        const std::vector<WorkingTurn>& source_turns, const std::string& episode_id) {
        TraceNodeInput node;
        node.tag = LogTag::Consolidate;
        node.node_kind = kind;
        node.edge_rel = relation;
        node.summary = summary;
        node.artifact_category = "consolidations";
        node.artifact_payload = payload;
        for (const auto& turn : source_turns)
            node.item_refs.push_back({"turn", std::to_string(turn.turn_id), "source"});
        if (!episode_id.empty()) node.item_refs.push_back({"episode", episode_id, "episode"});
        return logger_->log_node(node);
    };
    const int64_t first_tid = turns.front().turn_id;
    const int64_t last_tid  = turns.back().turn_id;
    bool batch_has_priority = false;
    for (const auto& t : turns) {
        if (t.priority_marked) { batch_has_priority = true; break; }
    }

    if (logger_ && logger_->enabled()) {
        TraceNodeInput sn;
        sn.tag       = LogTag::Consolidate;
        sn.depth     = CognitiveDepth::WorkerTool;
        sn.node_kind = "consolidation_start";
        sn.summary   = "start trigger=" + trigger_reason +
                       " turns=" + std::to_string(first_tid) + ".." + std::to_string(last_tid) +
                       " count=" + std::to_string(turns.size()) +
                       " has_priority=" + (batch_has_priority ? "true" : "false");
        for (const auto& t : turns) {
            sn.item_refs.push_back({"turn", std::to_string(t.turn_id), "source_turn", 0.0f});
        }
        trace.set_parent(logger_->log_node(sn));
    }

    // =========================================================================
    // LANGKAH 1 — MENULIS EPISODE (PEMILAHAN TOPIK & PERINGKASAN)
    // =========================================================================
    bool cancelled = false;
    std::string llm_err;
    const std::string step1_prompt = build_step1_user_prompt(turns);
    const std::string step1_raw = writer_fn_(step1_system_prompt(), step1_prompt, abort_sig, cancelled, llm_err);

    if (cancelled) {
        trace.status = "preempted";
        sum.preempted_by_chat = true;
        if (logger_ && logger_->enabled()) {
            logger_->log(LogTag::Consolidate, "preempted_by_chat di Langkah 1 (antrean tetap aman)");
        }
        return sum;
    }
    if (!llm_err.empty()) {
        trace.status = "error";
        sum.error_message = "Langkah 1 gagal: " + llm_err;
        if (logger_ && logger_->enabled()) logger_->log(LogTag::Error, sum.error_message);
        return sum;
    }

    if (logger_ && logger_->enabled() && logger_->config().log_consolidation_raw) {
        trace.set_parent(log_step("consolidation_step1", "extracted_step1", "step1_raw_output", step1_raw, turns, ""));
    }

    auto episode_drafts = FormatAParser::parse_episodes(step1_raw);

    // Jika ada [!INGAT] tetapi Langkah 1 mengembalikan SKIP/kosong, buat episode fallback minimal
    if (episode_drafts.empty() && batch_has_priority) {
        ParsedEpisodeDraft fb;
        fb.domain         = "Umum";
        fb.topic_name     = "Catatan";
        fb.topic_label    = "Umum/Catatan";
        fb.from_turn      = first_tid;
        fb.to_turn        = last_tid;
        fb.title          = "Catatan prioritas pengguna";
        for (const auto& t : turns) {
            if (t.priority_marked && t.role == "user") fb.events.push_back(t.content);
        }
        if (!fb.events.empty()) fb.summary = fb.events.front();
        fb.extract_atomic = true;
        episode_drafts.push_back(std::move(fb));
    }

    const std::string date_label = today_iso_date();
    size_t total_atomic_writes = 0;

    for (auto& ep : episode_drafts) {
        if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
            trace.status = "preempted";
            sum.preempted_by_chat = true;
            return sum;
        }

        if (ep.from_turn <= 0) ep.from_turn = first_tid;
        if (ep.to_turn < ep.from_turn) ep.to_turn = last_tid;

        const std::string topic_id = FormatAParser::make_topic_id(ep.domain, ep.topic_name);

        // Simpan Episode (Lapisan Dalam, non-searchable, rantai prev_episode_id otomatis di H-CSR!)
        memory::Json ep_meta = {
            {"topic_id",     topic_id},
            {"source_turns", {{"from_turn", ep.from_turn}, {"to_turn", ep.to_turn}}}
        };
        if (auto pit = last_episode_by_topic_.find(topic_id); pit != last_episode_by_topic_.end()) {
            ep_meta["prev_episode_id"] = pit->second;
        }

        auto ep_add = store_->add("episode", {
            {"metadata", ep_meta},
            {"llm_content", {
                {"topic_label", ep.topic_label},
                {"time_label",  date_label},
                {"title",       ep.title},
                {"summary",     ep.summary},
                {"events",      ep.events}
            }}
        });

        std::string created_ep_id;
        if (ep_add.ok()) {
            created_ep_id = ep_add.value.system.memory_id;
            last_episode_by_topic_[topic_id] = created_ep_id;
            ++sum.episodes_created;
            sum.created_ids.push_back(created_ep_id);
        }


        // =====================================================================
        // LANGKAH 2 — MENULIS ATOMIC MEMORY (COMPARE-THEN-DECIDE + GATEKEEPER)
        // =====================================================================
        std::vector<WorkingTurn> ep_turns;
        bool ep_has_priority = false;
        for (const auto& t : turns) {
            if (t.turn_id >= ep.from_turn && t.turn_id <= ep.to_turn) {
                if (t.priority_marked) ep_has_priority = true;
                ep_turns.push_back(t);
            }
        }
        if (ep_turns.empty()) {
            ep_turns = turns;
            ep_has_priority = batch_has_priority;
        }

        if (!ep.extract_atomic && !ep_has_priority) continue;

        // Ambil kandidat Atomic aktif lama yang relevan (#1..#K)
        std::vector<memory::MemoryRecord> candidates;
        memory::MemorySearchQuery cq;
        cq.top_k = cfg_.candidate_top_k;
        if (auto sr = store_->search(ep.title + " " + ep.summary, cq); sr) {
            for (auto& h : sr.value.hits) candidates.push_back(std::move(h.record));
        }

        GatekeeperReport report;
        std::string retry_hint;
        for (int attempt = 0; attempt <= cfg_.gatekeeper_max_retries; ++attempt) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
                trace.status = "preempted";
                sum.preempted_by_chat = true;
                return sum;
            }
            const std::string step2_prompt = build_step2_user_prompt(ep, ep_turns, candidates, retry_hint);
            const std::string step2_raw = writer_fn_(step2_system_prompt(), step2_prompt, abort_sig, cancelled, llm_err);
            if (cancelled) {
                trace.status = "preempted";
                sum.preempted_by_chat = true;
                return sum;
            }
            if (!llm_err.empty()) break;

            if (logger_ && logger_->enabled() && logger_->config().log_consolidation_raw) {
                log_step("consolidation_step2", "decided_step2",
                             "step2_raw_output ep=" + created_ep_id + " attempt=" + std::to_string(attempt + 1),
                             step2_raw, ep_turns, created_ep_id);
            }

            auto raw_ops = FormatAParser::parse_atomic_ops(step2_raw);
            report = gatekeeper_.filter(raw_ops, candidates, ep_has_priority, store_);
            if (!report.missed_priority_remember) break;

            retry_hint = "Giliran bertanda [!INGAT] tidak boleh diabaikan (NONE). Wajib hasilkan minimal 1 aksi ADD/REINFORCE/SUPERSEDE.";
        }

        if (logger_ && logger_->enabled() && !report.notes.empty()) {
            std::ostringstream nd;
            for (size_t i = 0; i < report.notes.size(); ++i) {
                if (i > 0) nd << "\n";
                nd << "- " << report.notes[i];
            }
            log_step("gatekeeper", "validated_by", "gatekeeper_notes ep=" + created_ep_id, nd.str(), ep_turns, created_ep_id);
        }

        // Terapkan seluruh aksi yang lolos PostWriteGatekeeper ke MemoryStore
        for (const auto& vop : report.accepted_ops) {
            const std::string tpl_id = kind_to_template_id(vop.op.kind);
            memory::Json payload = {
                {"epistemic", memory::epistemic_name(vop.op.epistemic)},
                {"metadata", {
                    {"scope",             vop.op.scope},
                    {"domain",            ep.domain},
                    {"topic_id",          topic_id},
                    {"entities",          vop.op.entities},
                    {"priority_marked",   ep_has_priority},
                    {"origin_episode_id", created_ep_id}
                }},
                {"llm_content", {
                    {"topic_label", vop.op.scope == "global" ? "Global" : ep.topic_label},
                    {"text",        vop.op.text}
                }}
            };

            std::string affected_id;
            if (vop.op.action == AtomicOpKind::Add) {
                if (auto r = store_->add(tpl_id, payload); r) {
                    affected_id = r.value.system.memory_id;
                    ++sum.atomics_added;
                    ++total_atomic_writes;
                    sum.created_ids.push_back(affected_id);
                }
            } else if (vop.op.action == AtomicOpKind::Reinforce) {
                if (auto old = store_->get(vop.resolved_target_id); old) {
                    auto meta = old.value.metadata;
                    if (!created_ep_id.empty()) {
                        if (!meta.contains("supporting_episode_ids") || !meta["supporting_episode_ids"].is_array()) {
                            meta["supporting_episode_ids"] = memory::Json::array();
                        }
                        meta["supporting_episode_ids"].push_back(created_ep_id);
                    }
                    memory::EpistemicLevel next_ep = old.value.system.epistemic;
                    if (vop.op.promote && next_ep == memory::EpistemicLevel::Hypothesis) {
                        next_ep = ep_has_priority ? memory::EpistemicLevel::UserFact
                                                  : memory::EpistemicLevel::Observation;
                    }
                    memory::Json upd = {
                        {"epistemic",   memory::epistemic_name(next_ep)},
                        {"metadata",    meta},
                        {"llm_content", old.value.llm_content}
                    };
                    if (auto r = store_->overwrite(vop.resolved_target_id, upd); r) {
                        affected_id = r.value.system.memory_id;
                        ++sum.atomics_reinforced;
                        ++total_atomic_writes;
                    }
                }
            } else if (vop.op.action == AtomicOpKind::Supersede) {
                if (auto r = store_->supersede(vop.resolved_target_id, payload, tpl_id); r) {
                    affected_id = r.value.new_record.system.memory_id;
                    ++sum.atomics_superseded;
                    ++total_atomic_writes;
                    sum.created_ids.push_back(affected_id);
                }
            } else if (vop.op.action == AtomicOpKind::Contradict) {
                if (auto r = store_->add(tpl_id, payload); r) {
                    affected_id = r.value.system.memory_id;
                    (void)store_->link(affected_id, vop.resolved_target_id,
                                       memory::RelationType::Contradicts, created_ep_id);
                    ++sum.atomics_contradicted;
                    ++total_atomic_writes;
                    sum.created_ids.push_back(affected_id);
                }
            }

            // Pasang LINK tambahan ke kandidat #k yang lolos validasi
            if (!affected_id.empty()) {
                for (const auto& [rel, target_id] : vop.resolved_links) {
                    (void)store_->link(affected_id, target_id, rel, created_ep_id);
                }
            }
        }

        // Safe Fallback Gerbang #5: jika [!INGAT] tetap terlewat setelah seluruh retry
        if (ep_has_priority && report.missed_priority_remember) {
            for (const auto& t : ep_turns) {
                if (!t.priority_marked || t.content.empty()) continue;
                memory::Json fb_payload = {
                    {"epistemic", "user_fact"},
                    {"metadata", {
                        {"scope",             "topic"},
                        {"domain",            ep.domain},
                        {"topic_id",          topic_id},
                        {"priority_marked",   true},
                        {"origin_episode_id", created_ep_id}
                    }},
                    {"llm_content", {
                        {"topic_label", ep.topic_label},
                        {"text",        PostWriteGatekeeper::clamp_sentences(t.content, cfg_.max_atomic_sentences)}
                    }}
                };
                if (auto r = store_->add("atomic.fact", fb_payload); r) {
                    ++sum.priority_fallbacks;
                    ++total_atomic_writes;
                    sum.created_ids.push_back(r.value.system.memory_id);
                }
            }
        }
    }

    // Tandai seluruh giliran pada batch ini telah terkonsolidasi & flush search_index
    (void)turn_stream_->mark_consolidated(last_tid);
    (void)store_->flush();

    sum.completed               = true;
    sum.consolidated_up_to_turn = last_tid;

    if (logger_ && logger_->enabled()) {
        std::ostringstream msg;
        msg << "done up_to_turn=" << last_tid
            << " ep=" << sum.episodes_created
            << " add=" << sum.atomics_added
            << " reinf=" << sum.atomics_reinforced
            << " sup=" << sum.atomics_superseded
            << " contra=" << sum.atomics_contradicted
            << " prio_fb=" << sum.priority_fallbacks;
        TraceNodeInput node;
        node.tag = LogTag::Consolidate;
        node.node_kind = "consolidation_done";
        node.summary = msg.str();
        for (const auto& turn : turns)
            node.item_refs.push_back({"turn", std::to_string(turn.turn_id), "source"});
        for (const auto& id : sum.created_ids)
            node.item_refs.push_back({"memory", id, "created"});
        logger_->log_node(node);
    }
    return sum;
}

ConsolidationSummary ConsolidationEngine::run_once(const std::string& trigger_reason,
                                                    std::shared_ptr<std::atomic<bool>> abort_sig) {
    std::lock_guard<std::mutex> lock(exec_mtx_);
    if (!abort_sig) abort_sig = std::make_shared<std::atomic<bool>>(false);
    std::atomic_store(&active_abort_, abort_sig);
    running_.store(true, std::memory_order_release);
    auto res = execute_batch_locked(trigger_reason, abort_sig);
    running_.store(false, std::memory_order_release);
    std::atomic_store(&active_abort_, std::shared_ptr<std::atomic<bool>>{});
    return res;
}

bool ConsolidationEngine::trigger_async(const std::string& trigger_reason) {
    if (!cfg_.enabled || running_.load(std::memory_order_acquire)) return false;

    std::lock_guard<std::mutex> tlock(thread_mtx_);
    if (worker_thread_.joinable()) {
        if (running_.load(std::memory_order_acquire)) return false;
        worker_thread_.join();
    }

    auto abort_sig = std::make_shared<std::atomic<bool>>(false);
    std::atomic_store(&active_abort_, abort_sig);
    running_.store(true, std::memory_order_release);

    worker_thread_ = std::thread([this, trigger_reason, abort_sig]() {
        {
            std::lock_guard<std::mutex> lock(exec_mtx_);
            (void)execute_batch_locked(trigger_reason, abort_sig);
        }
        running_.store(false, std::memory_order_release);
    });
    return true;
}

void ConsolidationEngine::preempt_for_chat() {
    std::lock_guard<std::mutex> tlock(thread_mtx_);
    if (auto abort = std::atomic_load(&active_abort_)) {
        abort->store(true, std::memory_order_relaxed);
    }
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
    std::atomic_store(&active_abort_, std::shared_ptr<std::atomic<bool>>{});
    running_.store(false, std::memory_order_release);
}

void ConsolidationEngine::shutdown() {
    preempt_for_chat();
}

} // namespace simulacrum::agent
