#include <nlohmann/json.hpp>
#include "agent/pipeline/recall_orchestrator.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace simulacrum::agent {

namespace {

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string json_str(const memory::Json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key) || !obj[key].is_string()) return "";
    return obj[key].get<std::string>();
}

} // namespace

RecallOrchestrator::RecallOrchestrator(const RecallConfig& cfg,
                                       memory::MemoryStore* store,
                                       FocusManager* focus,
                                       AgentDebugLogger* logger)
    : cfg_(cfg), store_(store), focus_(focus), logger_(logger) {}

int RecallOrchestrator::kind_priority(const std::string& storage_group) {
    // Prioritas LAM v2 Bab 3.2: Keputusan -> Preferensi -> Fakta -> Status -> Prosedur -> Jangkar Dokumen
    if (storage_group == "decision")   return 1;
    if (storage_group == "preference") return 2;
    if (storage_group == "fact")       return 3;
    if (storage_group == "state")      return 4;
    if (storage_group == "procedure")  return 5;
    if (storage_group == "doc_anchor") return 6;
    return 7;
}

float RecallOrchestrator::compute_entity_boost(const memory::MemoryRecord& rec,
                                               const std::string& lower_input,
                                               float boost_value) {
    if (boost_value <= 0.0f || !rec.metadata.contains("entities") || !rec.metadata["entities"].is_array()) {
        return 0.0f;
    }
    for (const auto& e : rec.metadata["entities"]) {
        if (!e.is_string()) continue;
        const std::string ent = ascii_lower(e.get<std::string>());
        if (ent.size() >= 2 && lower_input.find(ent) != std::string::npos) {
            return boost_value;
        }
    }
    return 0.0f;
}

RecallBundle RecallOrchestrator::recall(const std::string& user_input,
                                        const AgentTurnSignals& signals,
                                        int64_t now_ms, bool allow_focus_shift,
                                        bool single_unless_associated) const {
    RecallBundle bundle;
    if (!store_ || !store_->is_open() || store_->is_read_only()) return bundle;

    if (focus_ && allow_focus_shift) {
        bundle.cooldown_fired = focus_->apply_cooldown(now_ms);
    }

    if (signals.suppress_recall) {
        bundle.suppressed = true;
        if (logger_ && logger_->enabled()) {
            TraceNodeInput node;
            node.tag       = LogTag::MemoryL1;
            node.depth     = CognitiveDepth::Chat;
            node.node_kind = "recall_l1";
            node.summary   = "suppressed=true";
            node.edge_rel  = "queried_l1";
            if (!signals.log_node_id.empty()) node.parent_nodes = {signals.log_node_id};
            bundle.l1_node_id = logger_->log_node(node);
        }
        return bundle;
    }

    const std::string lower_input = ascii_lower(user_input);

    // =========================================================================
    // LAPISAN 1 — PROAKTIF DANGKAL (0-HOP, ATOMIC AKTIF SAJA)
    // =========================================================================
    std::unordered_map<std::string, ScoredMemoryItem> best_by_id;
    size_t total_scanned = 0;

    memory::MemorySearchQuery q1;
    q1.top_k     = std::max<size_t>(cfg_.shallow_top_k * 2, 12);
    q1.min_score = std::min({cfg_.warm_topic_threshold, cfg_.global_threshold, cfg_.dormant_wake_threshold}) -
                   cfg_.entity_exact_boost;

    for (const auto& clause : signals.query_clauses) {
        if (clause.empty()) continue;
        auto sr = store_->search(clause, q1);
        if (!sr) continue;
        total_scanned += sr.value.total_scanned;

        for (auto& hit : sr.value.hits) {
            const float boost = compute_entity_boost(hit.record, lower_input, cfg_.entity_exact_boost);
            const float eff_score = std::min(1.0f, hit.score + boost);
            const std::string id = hit.record.system.memory_id; // salin sebelum record di-move
            auto it = best_by_id.find(id);
            if (it == best_by_id.end() || eff_score > it->second.score) {
                best_by_id[id] = ScoredMemoryItem{eff_score, std::move(hit.record), ""};
            }
        }
    }

    // Evaluasi Focus Shift (Topik Hangat vs Dorman)
    const std::string warm_topic_id = focus_ ? focus_->state().warm_topic_id : "";
    float best_warm_score    = 0.0f;
    float best_dormant_score = 0.0f;
    std::string best_dormant_tid;
    std::string best_dormant_tlabel;
    std::string best_dormant_domain;

    for (const auto& [_, item] : best_by_id) {
        const std::string scope = json_str(item.record.metadata, "scope");
        if (scope == "global") continue;
        const std::string tid = json_str(item.record.metadata, "topic_id");
        if (tid.empty()) continue;

        if (!warm_topic_id.empty() && tid == warm_topic_id) {
            best_warm_score = std::max(best_warm_score, item.score);
        } else if (item.score > best_dormant_score) {
            best_dormant_score  = item.score;
            best_dormant_tid    = tid;
            best_dormant_tlabel = json_str(item.record.llm_content, "topic_label");
            best_dormant_domain = json_str(item.record.metadata, "domain");
        }
    }

    if (focus_ && allow_focus_shift) {
        bundle.focus_shifted = focus_->evaluate_focus_shift(
            best_warm_score, best_dormant_score,
            best_dormant_tid, best_dormant_tlabel, best_dormant_domain, now_ms);
        if (!bundle.focus_shifted) focus_->touch(now_ms);
    }

    const std::string active_warm_tid = focus_ ? focus_->state().warm_topic_id : "";

    // Saring kandidat berdasarkan ambang Topik Hangat / Global / Dorman
    for (auto& [_, item] : best_by_id) {
        const std::string scope = json_str(item.record.metadata, "scope");
        const std::string tid   = json_str(item.record.metadata, "topic_id");

        bool accept = false;
        if (scope == "global") {
            accept = (item.score >= cfg_.global_threshold);
        } else if (!active_warm_tid.empty() && tid == active_warm_tid) {
            accept = (item.score >= cfg_.warm_topic_threshold);
        } else {
            accept = (item.score >= cfg_.dormant_wake_threshold);
        }

        if (accept) bundle.shallow_items.push_back(std::move(item));
    }

    // Urutkan sesuai prioritas jenis LAM v2 lalu skor tertinggi
    std::sort(bundle.shallow_items.begin(), bundle.shallow_items.end(),
              [](const ScoredMemoryItem& a, const ScoredMemoryItem& b) {
                  const int pa = kind_priority(a.record.system.storage_group);
                  const int pb = kind_priority(b.record.system.storage_group);
                  if (std::abs(a.score - b.score) > 0.08f) return a.score > b.score;
                  if (pa != pb) return pa < pb;
                  return a.score > b.score;
              });
    if (bundle.shallow_items.size() > cfg_.shallow_top_k) {
        bundle.shallow_items.resize(cfg_.shallow_top_k);
    }

    if (logger_ && logger_->enabled()) {
        std::ostringstream detail;
        detail.imbue(std::locale::classic());
        nlohmann::json jhits = nlohmann::json::array();
        std::vector<TraceItemRef> refs;
        refs.reserve(bundle.shallow_items.size());

        for (size_t i = 0; i < bundle.shallow_items.size(); ++i) {
            const auto& it = bundle.shallow_items[i];
            if (i > 0) detail << "\n";
            detail << (i + 1) << ") " << it.record.system.memory_id
                   << " [" << it.record.system.template_id
                   << " | " << memory::epistemic_name(it.record.system.epistemic)
                   << (it.record.system.has_conflict ? " | !KONFLIK" : "")
                   << "] score=" << std::fixed << std::setprecision(3) << it.score;

            refs.push_back({"memory", it.record.system.memory_id, "l1_hit", it.score});
            if (logger_->config().split_long_logs) {
                jhits.push_back({
                    {"memory_id", it.record.system.memory_id},
                    {"template_id", it.record.system.template_id},
                    {"epistemic", memory::epistemic_name(it.record.system.epistemic)},
                    {"has_conflict", it.record.system.has_conflict},
                    {"score", it.score},
                    {"rendered", store_->render_record(it.record)}
                });
            }
        }

        TraceNodeInput node;
        node.tag       = LogTag::MemoryL1;
        node.node_kind = "recall_l1";
        node.summary   = "scanned=" + std::to_string(total_scanned) +
                         " warm_topic=" + (active_warm_tid.empty() ? "none" : active_warm_tid) +
                         " hits=" + std::to_string(bundle.shallow_items.size());
        node.topic_id  = active_warm_tid;
        node.edge_rel  = "queried_l1";
        node.item_refs = std::move(refs);
        if (!signals.log_node_id.empty()) node.parent_nodes = {signals.log_node_id};

        if (logger_->config().split_long_logs) {
            node.artifact_category = "selections";
            node.artifact_payload  = nlohmann::json{
                {"layer", "L1"},
                {"scanned", total_scanned},
                {"warm_topic_id", active_warm_tid},
                {"hits", std::move(jhits)}
            }.dump();
            node.payload_is_json = true;
        } else {
            node.artifact_payload = detail.str();
        }
        bundle.l1_node_id = logger_->log_node(node);
    }

    // =========================================================================
    // LAPISAN 2 — EKSPANSI ASOSIASI (INTENT-GATED, 5 ARAH VIA ANCHOR/H-CSR)
    // =========================================================================
    if (signals.expand.any() && !bundle.shallow_items.empty()) {
        std::vector<std::string> anchor_ids;
        std::unordered_set<std::string> seen_ids;
        for (const auto& it : bundle.shallow_items) {
            anchor_ids.push_back(it.record.system.memory_id);
            seen_ids.insert(it.record.system.memory_id);
        }

        auto push_unique = [&](const memory::MemoryRecord& rec, float score, const std::string& reason) {
            if (seen_ids.insert(rec.system.memory_id).second) {
                bundle.expansion_items.push_back({score, rec, reason});
            }
        };

        // Arah 1: Episode asal (Atomic -> Episode)
        if (signals.expand.episodes && cfg_.max_expanded_episodes > 0) {
            memory::GraphQuery gq;
            gq.relations = {memory::RelationType::OriginEpisode, memory::RelationType::SupportedByEpisode};
            gq.direction = memory::TraverseDirection::Outgoing;
            gq.max_depth = 1;
            gq.max_nodes = cfg_.max_expanded_episodes;
            if (auto tr = store_->traverse(anchor_ids, gq); tr) {
                for (const auto& node : tr.value.nodes) {
                    push_unique(node.record, 1.0f, "episode");
                }
            }
        }

        // Arah 2: Dokumen / Jangkar Dokumen terkait (AnchorScope pada grup doc_anchor)
        if (signals.expand.documents && cfg_.max_expanded_doc_anchors > 0) {
            memory::MemorySearchQuery dq;
            dq.top_k                     = cfg_.max_expanded_doc_anchors;
            dq.storage_groups            = {"doc_anchor"};
            dq.anchor_scope.anchor_ids   = anchor_ids;
            dq.anchor_scope.relations    = {memory::RelationType::RelatedTo,
                                            memory::RelationType::DependsOn,
                                            memory::RelationType::Supports};
            dq.anchor_scope.max_hops     = 1;
            if (auto dr = store_->search(user_input, dq); dr) {
                for (const auto& h : dr.value.hits) {
                    push_unique(h.record, h.score, "doc_anchor");
                }
            }
        }

        // Arah 3: Tetangga asosiasi (Anchor-Scoped Semantic Search)
        if (signals.expand.neighbors_or_domain && cfg_.max_expanded_neighbors > 0) {
            memory::MemorySearchQuery nq;
            nq.top_k                   = cfg_.max_expanded_neighbors;
            nq.anchor_scope.anchor_ids = anchor_ids;
            nq.anchor_scope.relations  = {memory::RelationType::RelatedTo,
                                          memory::RelationType::DependsOn,
                                          memory::RelationType::Supports};
            nq.anchor_scope.direction  = memory::TraverseDirection::Both;
            nq.anchor_scope.max_hops   = 2;
            if (auto nr = store_->search(user_input, nq); nr) {
                for (const auto& h : nr.value.hits) {
                    push_unique(h.record, h.score, "neighbor");
                }
            }
        }

        // Arah 4: Rantai Superseded (riwayat perubahan)
        if (signals.expand.superseded && cfg_.max_superseded_chain > 0) {
            for (const auto& aid : anchor_ids) {
                if (auto cr = store_->get_supersede_chain(aid, cfg_.max_superseded_chain); cr) {
                    for (const auto& node : cr.value.nodes) {
                        push_unique(node.record, 1.0f / (1.0f + static_cast<float>(node.depth)), "superseded");
                    }
                }
            }
        }

        // Arah 5: Klarifikasi Konflik (!KONFLIK)
        if (signals.expand.conflicts && cfg_.max_conflict_items > 0) {
            size_t added = 0;
            for (const auto& aid : anchor_ids) {
                if (added >= cfg_.max_conflict_items) break;
                if (auto cr = store_->get_conflicts(aid); cr) {
                    for (const auto& node : cr.value.nodes) {
                        if (added >= cfg_.max_conflict_items) break;
                        push_unique(node.record, 1.0f, "conflict");
                        ++added;
                    }
                }
            }
        }

        if (logger_ && logger_->enabled()) {
            std::ostringstream detail;
            nlohmann::json jexp = nlohmann::json::array();
            std::vector<TraceItemRef> refs;
            refs.reserve(bundle.expansion_items.size());

            for (size_t i = 0; i < bundle.expansion_items.size(); ++i) {
                const auto& it = bundle.expansion_items[i];
                if (i > 0) detail << "\n";
                detail << (i + 1) << ") " << it.record.system.memory_id
                       << " [" << it.expansion_reason << " | " << it.record.system.template_id << "]";

                refs.push_back({
                    it.expansion_reason == "episode" ? "episode" : "memory",
                    it.record.system.memory_id,
                    "l2_" + it.expansion_reason,
                    it.score
                });
                if (logger_->config().split_long_logs) {
                    jexp.push_back({
                        {"memory_id", it.record.system.memory_id},
                        {"reason", it.expansion_reason},
                        {"template_id", it.record.system.template_id},
                        {"score", it.score},
                        {"rendered", store_->render_record(it.record)}
                    });
                }
            }

            TraceNodeInput node;
            node.tag       = LogTag::MemoryL2;
            node.depth     = CognitiveDepth::ReasoningPlanner;
            node.node_kind = "recall_l2";
            node.summary   = "dirs=" + signals.expand.summary_list() +
                             " anchors=" + std::to_string(anchor_ids.size()) +
                             " hits=" + std::to_string(bundle.expansion_items.size());
            node.topic_id  = active_warm_tid;
            node.edge_rel  = "expanded_to";
            node.item_refs = std::move(refs);
            if (!bundle.l1_node_id.empty()) node.parent_nodes = {bundle.l1_node_id};

            if (logger_->config().split_long_logs) {
                node.artifact_category = "selections";
                node.artifact_payload  = nlohmann::json{
                    {"layer", "L2"},
                    {"dirs", signals.expand.summary_list()},
                    {"anchors", anchor_ids},
                    {"hits", std::move(jexp)}
                }.dump();
                node.payload_is_json = true;
            } else {
                node.artifact_payload = detail.str();
            }
            bundle.l2_node_id = logger_->log_node(node);
        }
    }

    if (single_unless_associated && !bundle.shallow_items.empty()) {
        const auto anchor = bundle.shallow_items.front();
        const auto anchor_id = anchor.record.system.memory_id;
        const auto anchor_tid = json_str(anchor.record.metadata, "topic_id");
        const auto anchor_scope = json_str(anchor.record.metadata, "scope");
        std::unordered_set<std::string> linked_ids;
        memory::GraphQuery query;
        query.relations = {memory::RelationType::RelatedTo, memory::RelationType::DependsOn,
                           memory::RelationType::Supports, memory::RelationType::Contradicts,
                           memory::RelationType::OriginEpisode, memory::RelationType::SupportedByEpisode};
        query.direction = memory::TraverseDirection::Both;
        query.max_depth = 1;
        query.max_nodes = 16;
        if (auto traversal = store_->traverse({anchor_id}, query); traversal)
            for (const auto& node : traversal.value.nodes) linked_ids.insert(node.record.system.memory_id);
        std::vector<ScoredMemoryItem> selected{anchor};
        const auto max_items = std::max<size_t>(1, cfg_.strong_association_max_items);
        for (size_t i = 1; i < bundle.shallow_items.size() && selected.size() < max_items; ++i) {
            const auto& candidate = bundle.shallow_items[i];
            const auto topic = json_str(candidate.record.metadata, "topic_id");
            const auto scope = json_str(candidate.record.metadata, "scope");
            const bool same_topic = anchor_scope != "global" && scope != "global" &&
                !anchor_tid.empty() && anchor_tid == topic && candidate.score >= cfg_.strong_association_threshold;
            if (linked_ids.count(candidate.record.system.memory_id) || same_topic) selected.push_back(candidate);
        }
        bundle.shallow_items = std::move(selected);
        auto& expansions = bundle.expansion_items;
        expansions.erase(std::remove_if(expansions.begin(), expansions.end(), [&](const auto& item) {
            return linked_ids.count(item.record.system.memory_id) == 0;
        }), expansions.end());
    }

    // Ringkasan singkat untuk blok [memory] di TUI ChatCLI
    if (!bundle.empty()) {
        std::ostringstream ui;
        ui << "Recall: " << bundle.shallow_items.size() << " aktif";
        if (!bundle.expansion_items.empty()) {
            ui << " + " << bundle.expansion_items.size() << " ekspansi";
        }
        if (!active_warm_tid.empty()) {
            ui << " | fokus=" << active_warm_tid;
        }
        bundle.ui_summary = ui.str();
    }

    return bundle;
}

} // namespace simulacrum::agent
