#include "memory_retriever.hpp"
#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace simulacrum::agent {
namespace {

template <class T>
T checked_res(memoria::Result<T> result) {
    if (!result.ok()) throw std::runtime_error(result.error_message);
    return std::move(result.value);
}

std::string trim_ws(const std::string& text) {
    const auto left = text.find_first_not_of(" \t\r\n");
    if (left == std::string::npos) return {};
    const auto right = text.find_last_not_of(" \t\r\n");
    return text.substr(left, right - left + 1);
}

std::string to_lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

size_t utf8_advance_to_boundary(const std::string& s, size_t pos) {
    while (pos < s.size() && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) ++pos;
    return pos;
}

size_t utf8_retreat_to_boundary(const std::string& s, size_t pos) {
    if (pos > s.size()) pos = s.size();
    while (pos > 0 && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) --pos;
    return pos;
}

std::string consilium_core_text(const ConsiliumHistoryEntry& entry) {
    if (entry.context.is_object() && entry.context.contains("input") &&
        entry.context.at("input").is_string()) {
        const auto text = entry.context.at("input").get<std::string>();
        if (!text.empty()) return text;
    }
    if (!entry.search_text.empty()) return entry.search_text;
    return entry.summary;
}

std::string format_consilium_brief(const ConsiliumHistoryEntry& entry, const std::string& core_text) {
    std::string header = "[" + (entry.kind.empty() ? std::string("consilium") : entry.kind);
    if (!entry.route.empty()) header += "/" + entry.route;
    header += "] ";
    return header + (core_text.empty() ? entry.summary : core_text);
}

bool is_public_verifiable_record(const memoria::MemoryRecord& rec) {
    if (rec.system.has_conflict) return false;
    if (!rec.metadata.value("inject_to_llm", true)) return false;
    if (rec.system.epistemic == memoria::EpistemicLevel::Hypothesis) return false;
    return true;
}

std::string full_record_text(const memoria::MemoryRecord& rec) {
    if (rec.system.template_id == "episode") {
        std::string text = rec.llm_content.value("title", std::string()) + ": " +
                           rec.llm_content.value("summary", std::string());
        if (rec.llm_content.contains("events") && rec.llm_content.at("events").is_array()) {
            for (const auto& ev : rec.llm_content.at("events")) {
                if (ev.is_string() && !ev.get<std::string>().empty()) {
                    text += " | " + ev.get<std::string>();
                }
            }
        }
        return text;
    }
    if (rec.llm_content.is_object() && rec.llm_content.contains("text") &&
        rec.llm_content.at("text").is_string()) {
        return rec.llm_content.at("text").get<std::string>();
    }
    return rec.llm_content.dump();
}

bool is_word_ch(unsigned char c) {
    return std::isalnum(c) || c >= 0x80 || c == '-';
}

// Extract focused snippet when text exceeds max_bytes, keeping prefix label intact.
std::string format_with_auto_excerpt(const std::string& label_prefix,
                                     const std::string& body,
                                     const std::string& focus_query,
                                     size_t max_bytes) {
    const std::string full = label_prefix + body;
    if (full.size() <= max_bytes) return full;
    if (label_prefix.size() + 16 >= max_bytes) {
        return truncate_utf8_safe(full, max_bytes);
    }
    const size_t body_cap = max_bytes - label_prefix.size();
    return label_prefix + MemoryRetriever::extract_focused_excerpt(body, focus_query, body_cap);
}
} // namespace

MemoryRetriever::MemoryRetriever(const memoria::MemoriaStore& store,
                                 const MemoryLedger* ledger,
                                 const MemoryPipelineConfig& memory_cfg,
                                 const MemoryRetrievalConfig& retrieval_cfg,
                                 const MemoryRetentionConfig& retention_cfg)
    : store_(store),
      ledger_(ledger),
      memory_cfg_(memory_cfg),
      retrieval_cfg_(retrieval_cfg),
      retention_cfg_(retention_cfg) {}

bool MemoryRetriever::domain_allowed(const std::string& domain) const {
    if (!memory_cfg_.enabled) return domain == "explicit-user-note";
    return std::find(retrieval_cfg_.atomic.domains.begin(),
                     retrieval_cfg_.atomic.domains.end(),
                     domain) != retrieval_cfg_.atomic.domains.end();
}

std::string MemoryRetriever::extract_focused_excerpt(const std::string& text,
                                                     const std::string& focus,
                                                     size_t max_bytes) {
    if (max_bytes == 0) return {};
    if (text.size() <= max_bytes) return text;
    if (focus.empty() || max_bytes <= 8) return truncate_utf8_safe(text, max_bytes);

    const std::string low_text = to_lower_copy(text);
    const std::string low_focus = to_lower_copy(trim_ws(focus));
    const size_t ellipsis_reserve = 6; // "..." at start and/or end
    const size_t window = max_bytes > ellipsis_reserve ? (max_bytes - ellipsis_reserve) : max_bytes;

    size_t match_pos = std::string::npos;
    size_t match_len = 0;

    if (!low_focus.empty()) {
        match_pos = low_text.find(low_focus);
        if (match_pos != std::string::npos) {
            match_len = low_focus.size();
        } else {
            static const std::set<std::string> kQuestionWords = {
                "apa", "apakah", "siapa", "berapa", "kapan", "dimana", "bagaimana", "kenapa", "mengapa",
                "what", "who", "when", "where", "how", "which", "why"
            };
            static const std::set<std::string> kContextPreps = {
                "pada", "di", "dari", "untuk", "tentang", "dalam", "terkait", "mengenai",
                "in", "of", "for", "on", "about", "from", "regarding"
            };
            static const std::set<std::string> kStopWords = {
                "yang", "dan", "atau", "adalah", "itu", "ini", "ada", "bisa", "akan",
                "the", "and", "or", "is", "are", "was", "were", "this", "that", "with"
            };

            struct QueryToken {
                std::string word;
                bool is_target = true;
                size_t order = 0;
                size_t freq = 0;
                double weight = 1.0;
            };
            std::vector<QueryToken> qtokens;
            bool saw_question_word = false;
            bool in_context_clause = false;
            size_t i = 0;
            while (i < low_focus.size()) {
                while (i < low_focus.size() && !is_word_ch(static_cast<unsigned char>(low_focus[i]))) ++i;
                const size_t start = i;
                while (i < low_focus.size() && is_word_ch(static_cast<unsigned char>(low_focus[i]))) ++i;
                if (i <= start) continue;
                const std::string w = low_focus.substr(start, i - start);
                if (kQuestionWords.count(w)) {
                    saw_question_word = true;
                    continue;
                }
                if (kContextPreps.count(w)) {
                    if (saw_question_word && !qtokens.empty()) in_context_clause = true;
                    continue;
                }
                if (w.size() < 3 || kStopWords.count(w)) continue;
                auto existing = std::find_if(qtokens.begin(), qtokens.end(), [&](const QueryToken& qt) {
                    return qt.word == w;
                });
                if (existing != qtokens.end()) {
                    if (!in_context_clause) existing->is_target = true;
                    continue;
                }
                QueryToken qt;
                qt.word = w;
                qt.is_target = !in_context_clause;
                qt.order = qtokens.size();
                qtokens.push_back(std::move(qt));
            }

            struct Occurrence {
                size_t pos = 0;
                size_t end_pos = 0;
                size_t q_idx = 0;
            };
            std::vector<Occurrence> occs;
            for (size_t qi = 0; qi < qtokens.size(); ++qi) {
                const auto& w = qtokens[qi].word;
                size_t p = 0;
                while ((p = low_text.find(w, p)) != std::string::npos) {
                    occs.push_back({p, p + w.size(), qi});
                    ++qtokens[qi].freq;
                    p += w.size();
                }
                if (qtokens[qi].freq > 0) {
                    const double rarity = 1.0 / (1.0 + 0.5 * static_cast<double>(qtokens[qi].freq - 1));
                    const double target_mul = (saw_question_word && qtokens[qi].is_target) ? 2.5 : 1.0;
                    const bool has_code_char = std::any_of(w.begin(), w.end(), [](unsigned char c) {
                        return std::isdigit(c) || c == '-';
                    });
                    const double code_mul = has_code_char ? 1.15 : 1.0;
                    qtokens[qi].weight = rarity * target_mul * code_mul;
                }
            }

            if (!occs.empty()) {
                std::sort(occs.begin(), occs.end(), [](const Occurrence& a, const Occurrence& b) {
                    return a.pos < b.pos;
                });
                double best_score = -1.0;
                size_t best_start = occs.front().pos;
                size_t best_end = occs.front().end_pos;

                std::vector<size_t> in_win(qtokens.size(), 0);
                size_t left = 0;
                for (size_t right = 0; right < occs.size(); ++right) {
                    ++in_win[occs[right].q_idx];
                    while (left < right &&
                           (occs[right].end_pos - occs[left].pos > window || in_win[occs[left].q_idx] > 1)) {
                        --in_win[occs[left].q_idx];
                        ++left;
                    }
                    double score = 0.0;
                    for (size_t qi = 0; qi < qtokens.size(); ++qi) {
                        if (in_win[qi] > 0) score += qtokens[qi].weight;
                    }
                    // Bonus for adjacent query tokens appearing close together in the window
                    for (size_t k = left; k + 1 <= right; ++k) {
                        if (occs[k + 1].q_idx == occs[k].q_idx + 1 &&
                            occs[k + 1].pos <= occs[k].end_pos + 16) {
                            score += qtokens[occs[k].q_idx].is_target ? 0.6 : 0.25;
                        }
                    }
                    if (score > best_score ||
                        (score == best_score && (occs[right].end_pos - occs[left].pos) < (best_end - best_start))) {
                        best_score = score;
                        best_start = occs[left].pos;
                        best_end = occs[right].end_pos;
                    }
                }
                match_pos = best_start;
                match_len = best_end > best_start ? (best_end - best_start) : 1;
            }
        }
    }
    if (match_pos == std::string::npos) return truncate_utf8_safe(text, max_bytes);

    const size_t match_center = match_pos + match_len / 2;
    size_t start = match_center > window / 2 ? match_center - window / 2 : 0;
    if (start + window > text.size()) {
        start = text.size() > window ? text.size() - window : 0;
    }
    start = utf8_advance_to_boundary(text, start);
    if (start > match_pos) start = utf8_retreat_to_boundary(text, match_pos);
    size_t end = std::min(text.size(), start + window);
    end = utf8_retreat_to_boundary(text, end);
    if (end < match_pos + match_len && match_pos + match_len <= text.size()) {
        end = utf8_advance_to_boundary(text, std::min(text.size(), match_pos + match_len));
        if (end > window) {
            start = utf8_advance_to_boundary(text, end - window);
        } else {
            start = 0;
        }
    }
    std::string out;
    if (start > 0) out += "...";
    out += text.substr(start, end > start ? end - start : 0);
    if (end < text.size()) out += "...";
    return truncate_utf8_safe(out, max_bytes);
}

EvidenceBundle MemoryRetriever::recall_fast_path(const std::string& session_id,
                                                 const std::string& input,
                                                 const History& active_chat,
                                                 const RoleProfileConfig& profile,
                                                 int64_t now_ms) const {
    EvidenceBundle out;
    const size_t total_limit = std::max<size_t>(1,
        memory_cfg_.enabled
            ? std::min(retrieval_cfg_.max_total_hits, profile.speaker.max_evidence_hits)
            : std::min<size_t>(4, profile.speaker.max_evidence_hits));
    const size_t max_entry_chars = profile.speaker.max_entry_chars;
    std::set<std::string> seen;
    auto push_entries = [&](const std::vector<contextus::Entry>& entries, size_t& counter) {
        for (const auto& e : entries) {
            if (!seen.insert(e.content).second) continue;
            auto copy = e;
            copy.priority = -int(out.notes.size());
            out.notes.push_back(std::move(copy));
            ++counter;
            if (out.notes.size() >= total_limit) break;
        }
    };

    if (memory_cfg_.enabled) {
        // Tier 1: Active session history (Level 1 compact core text + dedupe vs active chat window)
        if (ledger_ && memory_cfg_.recall_history && retrieval_cfg_.history.enabled) {
            const int64_t hist_ttl = retention_cfg_.history.ttl_ms();
            const int64_t min_ts = hist_ttl > 0 ? (now_ms - hist_ttl) : 0;
            std::set<std::string> active_chat_set;
            if (profile.speaker.dedupe_active_chat) {
                for (const auto& recent : active_chat.recent_user_inputs(profile.speaker.history_window_turns)) {
                    const auto trimmed = trim_ws(recent);
                    if (!trimmed.empty()) active_chat_set.insert(trimmed);
                }
            }
            HistoryQuery hq;
            hq.query = input;
            hq.min_timestamp_ms = min_ts;
            hq.include_private = false;
            hq.include_related = retrieval_cfg_.history.include_related;
            hq.max_hops = retrieval_cfg_.history.max_hops;
            hq.max_related_per_hit = retrieval_cfg_.history.max_related_per_hit;
            hq.max_hits = profile.speaker.dedupe_active_chat
                ? (retrieval_cfg_.history.max_hits + active_chat_set.size())
                : retrieval_cfg_.history.max_hits;
            hq.min_score = retrieval_cfg_.history.min_score;
            auto matches = ledger_->query_history(session_id, hq);
            if (!matches.empty()) {
                std::vector<const ConsiliumHistoryMatch*> outside_active;
                std::vector<const ConsiliumHistoryMatch*> inside_active;
                for (const auto& m : matches) {
                    const auto key = trim_ws(consilium_core_text(m.entry));
                    if (profile.speaker.dedupe_active_chat && !key.empty() && active_chat_set.count(key)) {
                        inside_active.push_back(&m);
                    } else {
                        outside_active.push_back(&m);
                    }
                }
                std::vector<const ConsiliumHistoryMatch*> selected;
                if (!outside_active.empty()) {
                    selected = std::move(outside_active);
                } else if (!inside_active.empty()) {
                    selected.push_back(inside_active.front());
                }
                if (selected.size() > retrieval_cfg_.history.max_hits) {
                    selected.resize(retrieval_cfg_.history.max_hits);
                }
                std::vector<contextus::Entry> hist_entries;
                hist_entries.reserve(selected.size());
                const size_t max_related = retrieval_cfg_.history.include_related
                    ? retrieval_cfg_.history.max_related_per_hit : 0;
                for (const auto* m : selected) {
                    const auto core_text = consilium_core_text(m->entry);
                    std::string body = format_consilium_brief(m->entry, core_text);
                    size_t appended = 0;
                    for (const auto& rel : m->related) {
                        if (appended >= max_related) break;
                        if (rel.entry.route == "memory-miss") continue;
                        const auto rel_core = consilium_core_text(rel.entry);
                        const auto rel_key = trim_ws(rel_core);
                        if (profile.speaker.dedupe_active_chat && !rel_key.empty() &&
                            active_chat_set.count(rel_key)) {
                            continue;
                        }
                        body += " | terkait(" + rel.relation + "): " +
                                format_consilium_brief(rel.entry, rel_core);
                        ++appended;
                    }
                    const std::string formatted = format_with_auto_excerpt(
                        retrieval_cfg_.history.label_prefix, body, input, max_entry_chars);
                    const std::string entry_id = "hist:" + m->entry.event_id;
                    out.history_user_texts[entry_id] = core_text;
                    hist_entries.push_back({entry_id, {}, formatted, formatted.size() + 32, 0});
                }
                push_entries(hist_entries, out.history_hits);
                out.source_tier = "history";
                out.status = memoria::GroundingStatus::Grounded;
                out.reason = "session_history_match";
                if (retrieval_cfg_.early_stop || out.notes.size() >= total_limit) return out;
            }
        }

        // Tier 2: Compressed episodes stored entirely in MemoriaStore (Level 1 via render_record)
        if (memory_cfg_.recall_episodes && retrieval_cfg_.episode.enabled && out.notes.size() < total_limit) {
            auto ep_res = checked_res(store_.search_episodes(
                input,
                retrieval_cfg_.episode.max_hits,
                retrieval_cfg_.episode.min_score,
                retrieval_cfg_.episode.token_budget));
            out.has_oov = out.has_oov || !ep_res.telemetry.oov_identifiers.empty();
            if (ep_res.grounding.status == memoria::GroundingStatus::Grounded && !ep_res.hits.empty()) {
                const auto rmode = (profile.speaker.episode_render_mode == "full")
                    ? memoria::RenderMode::Full
                    : memoria::RenderMode::Compact;
                std::vector<contextus::Entry> ep_entries;
                ep_entries.reserve(ep_res.hits.size());
                for (const auto& h : ep_res.hits) {
                    out.top_score = std::max<double>(out.top_score, h.score);
                    const auto& rec = h.record;
                    std::string rendered = store_.render_record(rec, rmode);
                    if (rendered.empty()) {
                        rendered = rec.llm_content.value("title", std::string()) + ": " +
                                   rec.llm_content.value("summary", std::string());
                    }
                    const auto& prefix = retrieval_cfg_.episode.label_prefix;
                    const std::string effective_prefix =
                        (!prefix.empty() && rendered.rfind(prefix, 0) != 0) ? prefix : std::string();
                    const std::string formatted = format_with_auto_excerpt(
                        effective_prefix, rendered, input, max_entry_chars);
                    ep_entries.push_back({"ep:" + rec.system.memory_id, {}, formatted, formatted.size() + 32, 0});
                }
                push_entries(ep_entries, out.episode_hits);
                if (out.source_tier == "none" && out.episode_hits > 0) {
                    out.source_tier = "episode";
                    out.status = memoria::GroundingStatus::Grounded;
                    out.reason = ep_res.grounding.reason.empty() ? "episode_match" : ep_res.grounding.reason;
                }
                if (retrieval_cfg_.early_stop || out.notes.size() >= total_limit) return out;
            }
        }
    }

    // Tier 3: Atomic graph records in MemoriaStore (with deterministic Auto-Excerpt on long notes)
    if (memory_cfg_.enabled && !retrieval_cfg_.atomic.enabled) {
        if (out.notes.empty()) {
            out.status = memoria::GroundingStatus::Empty;
            out.reason = "no_usable_evidence";
        }
        return out;
    }

    memoria::RecallRequest request;
    request.query_text = input;
    if (memory_cfg_.enabled) {
        request.sectors = retrieval_cfg_.atomic.sectors;
        request.template_ids = retrieval_cfg_.atomic.template_ids;
        request.max_hits = retrieval_cfg_.atomic.max_hits;
        request.token_budget = retrieval_cfg_.atomic.token_budget;
        request.allow_graph_expansion = retrieval_cfg_.atomic.allow_graph_expansion;
        request.max_graph_hops = retrieval_cfg_.atomic.max_graph_hops;
    } else {
        request.sectors = {"fact"};
        request.template_ids = {"atomic.fact"};
        request.max_hits = 4;
        request.token_budget = 768;
        request.allow_graph_expansion = false;
    }
    auto recalled = checked_res(store_.recall(request));
    if (out.source_tier == "none") {
        out.status = recalled.grounding.status;
        out.reason = recalled.grounding.reason;
    }
    out.has_oov = out.has_oov || !recalled.telemetry.oov_identifiers.empty();
    std::vector<contextus::Entry> atomic_hits;
    for (const auto& hit : recalled.hits) {
        const auto& record = hit.record;
        if (record.system.has_conflict || !record.metadata.value("inject_to_llm", true)) continue;
        const auto domain = record.metadata.value("domain", std::string());
        if (memory_cfg_.enabled) {
            if (!domain_allowed(domain)) continue;
        } else {
            if (record.system.template_id != "atomic.fact" || !domain_allowed(domain)) continue;
        }
        const auto text = record.llm_content.at("text").get<std::string>();
        out.top_score = std::max<double>(out.top_score, hit.score);
        const std::string label = memory_cfg_.enabled ? retrieval_cfg_.atomic.label_prefix : std::string();
        const std::string formatted = format_with_auto_excerpt(label, text, input, max_entry_chars);
        atomic_hits.push_back({record.system.memory_id, {}, formatted, formatted.size() + 32, 0});
    }

    if (memory_cfg_.enabled) {
        if (out.notes.size() < total_limit &&
            recalled.grounding.status == memoria::GroundingStatus::Grounded) {
            push_entries(atomic_hits, out.atomic_hits);
        }
        if (out.source_tier == "none") {
            if (out.atomic_hits > 0) {
                out.source_tier = "atomic";
            } else if (out.status == memoria::GroundingStatus::Grounded) {
                out.status = memoria::GroundingStatus::Empty;
                out.reason = "no_usable_evidence";
            }
        }
    } else {
        for (auto& e : atomic_hits) {
            e.priority = -int(out.notes.size());
            out.notes.push_back(std::move(e));
        }
        out.atomic_hits = out.notes.size();
        out.source_tier = out.atomic_hits > 0 ? "atomic" : "none";
        if (out.notes.empty() && out.status == memoria::GroundingStatus::Grounded) {
            out.status = memoria::GroundingStatus::Empty;
            out.reason = "no_explicit_user_note";
        }
    }
    return out;
}

std::vector<RetrievalHit> MemoryRetriever::search(const std::string& session_id,
                                                  const std::string& tier,
                                                  const std::string& query,
                                                  size_t max_hits,
                                                  int64_t now_ms,
                                                  size_t snippet_cap) const {
    std::vector<RetrievalHit> out;
    if (query.empty() || max_hits == 0) return out;
    const bool want_all = (tier.empty() || tier == "all");

    if ((want_all || tier == "history") && ledger_ && memory_cfg_.enabled) {
        HistoryQuery hq;
        hq.query = query;
        const int64_t hist_ttl = retention_cfg_.history.ttl_ms();
        hq.min_timestamp_ms = hist_ttl > 0 ? (now_ms - hist_ttl) : 0;
        hq.include_private = false;
        hq.include_related = false;
        hq.max_hits = max_hits;
        hq.min_score = std::min(retrieval_cfg_.history.min_score, 0.2f);
        for (const auto& m : ledger_->query_history(session_id, hq)) {
            if (m.entry.visibility != "public") continue;
            const auto core = consilium_core_text(m.entry);
            out.push_back({
                "hist:" + m.entry.event_id,
                "history",
                truncate_utf8_safe(core, snippet_cap),
                "user_fact",
                "public",
                m.score,
                core.size() > snippet_cap
            });
            if (out.size() >= max_hits && !want_all) return out;
        }
    }

    if (want_all || tier == "episode") {
        auto ep_res = store_.search_episodes(
            query,
            max_hits,
            std::min(retrieval_cfg_.episode.min_score, 0.2f),
            retrieval_cfg_.episode.token_budget);
        if (ep_res.ok()) {
            for (const auto& h : ep_res.value.hits) {
                if (!is_public_verifiable_record(h.record)) continue;
                std::string snippet = store_.render_record(h.record, memoria::RenderMode::Compact);
                if (snippet.empty()) {
                    snippet = h.record.llm_content.value("title", std::string()) + ": " +
                              h.record.llm_content.value("summary", std::string());
                }
                const bool has_hidden_events =
                    h.record.llm_content.contains("events") &&
                    h.record.llm_content.at("events").is_array() &&
                    !h.record.llm_content.at("events").empty();
                out.push_back({
                    "ep:" + h.record.system.memory_id,
                    "episode",
                    truncate_utf8_safe(snippet, snippet_cap),
                    "user_fact",
                    "public",
                    h.score,
                    has_hidden_events || snippet.size() > snippet_cap
                });
                if (out.size() >= max_hits && !want_all) return out;
            }
        }
    }

    if (want_all || tier == "atomic") {
        memoria::RecallRequest req;
        req.query_text = query;
        req.sectors = retrieval_cfg_.atomic.sectors;
        req.template_ids = retrieval_cfg_.atomic.template_ids;
        req.max_hits = max_hits;
        req.token_budget = retrieval_cfg_.atomic.token_budget;
        req.allow_graph_expansion = retrieval_cfg_.atomic.allow_graph_expansion;
        req.max_graph_hops = retrieval_cfg_.atomic.max_graph_hops;
        auto recalled = store_.recall(req);
        if (recalled.ok()) {
            for (const auto& hit : recalled.value.hits) {
                if (!is_public_verifiable_record(hit.record)) continue;
                const auto domain = hit.record.metadata.value("domain", std::string());
                if (!domain_allowed(domain)) continue;
                const auto text = hit.record.llm_content.value("text", std::string());
                if (text.empty()) continue;
                out.push_back({
                    hit.record.system.memory_id,
                    "atomic",
                    truncate_utf8_safe(text, snippet_cap),
                    hit.record.system.epistemic == memoria::EpistemicLevel::None
                        ? "user_fact"
                        : memoria::epistemic_name(hit.record.system.epistemic),
                    "public",
                    hit.score,
                    text.size() > snippet_cap
                });
                if (out.size() >= max_hits && !want_all) return out;
            }
        }
    }
    if (out.size() > max_hits) out.resize(max_hits);
    return out;
}

std::optional<std::pair<std::string, std::string>> MemoryRetriever::read_excerpt(
    const std::string& session_id,
    const std::string& ref_id,
    const std::string& focus,
    size_t max_excerpt_chars) const {
    if (ref_id.empty() || max_excerpt_chars == 0) return std::nullopt;

    if (ref_id.rfind("hist:", 0) == 0) {
        if (!ledger_) return std::nullopt;
        HistoryQuery hq;
        hq.event_id = ref_id.substr(5);
        hq.include_private = false;
        hq.include_related = false;
        hq.max_hits = 1;
        const auto matches = ledger_->query_history(session_id, hq);
        if (matches.empty() || matches.front().entry.visibility != "public") return std::nullopt;
        const auto& e = matches.front().entry;
        std::string full = consilium_core_text(e);
        if (e.context.is_object() && e.context.contains("outcome") && e.context.at("outcome").is_string()) {
            const auto outcome = e.context.at("outcome").get<std::string>();
            if (!outcome.empty() && outcome != full) full += " | Balasan: " + outcome;
        }
        return std::make_pair(std::string("history"),
                              extract_focused_excerpt(full, focus, max_excerpt_chars));
    }

    const bool is_ep = ref_id.rfind("ep:", 0) == 0;
    const std::string mem_id = is_ep ? ref_id.substr(3) : ref_id;
    auto rec_res = store_.get(mem_id);
    if (!rec_res.ok()) return std::nullopt;
    const auto& rec = rec_res.value;
    if (!is_public_verifiable_record(rec)) return std::nullopt;
    if (!is_ep) {
        const auto domain = rec.metadata.value("domain", std::string());
        if (!domain_allowed(domain)) return std::nullopt;
    }
    const std::string full = full_record_text(rec);
    const std::string tier = (is_ep || rec.system.template_id == "episode") ? "episode" : "atomic";
    return std::make_pair(tier, extract_focused_excerpt(full, focus, max_excerpt_chars));
}

std::vector<RetrievalHit> MemoryRetriever::traverse_links(const std::string& session_id,
                                                          const std::string& ref_id,
                                                          uint32_t max_hops,
                                                          size_t snippet_cap) const {
    std::vector<RetrievalHit> out;
    if (ref_id.empty()) return out;
    const uint32_t hops = std::clamp<uint32_t>(max_hops, 1, 2);

    if (ref_id.rfind("hist:", 0) == 0) {
        if (!ledger_) return out;
        const auto rels = ledger_->related_entries(session_id, ref_id.substr(5),
                                                   /*include_private=*/false, hops, 6);
        for (const auto& lk : rels) {
            if (lk.entry.visibility != "public") continue;
            const auto text = "(" + lk.relation + ") " + consilium_core_text(lk.entry);
            out.push_back({
                "hist:" + lk.entry.event_id,
                "history",
                truncate_utf8_safe(text, snippet_cap),
                "user_fact",
                "public",
                1.0f / static_cast<float>(lk.hop + 1),
                text.size() > snippet_cap
            });
        }
        return out;
    }

    const std::string raw_id = (ref_id.rfind("ep:", 0) == 0) ? ref_id.substr(3) : ref_id;
    memoria::GraphQuery gq;
    gq.relations = {
        memoria::RelationType::OriginEpisode,
        memoria::RelationType::RelatedTo,
        memoria::RelationType::Supports,
        memoria::RelationType::DependsOn
    };
    gq.direction = memoria::TraverseDirection::Both;
    gq.max_depth = hops;
    gq.max_nodes = 8;
    auto graph = store_.traverse({raw_id}, gq);
    if (!graph.ok()) return out;
    for (const auto& node : graph.value.nodes) {
        const auto& rec = node.record;
        const auto& mem_id = rec.system.memory_id;
        if (mem_id.empty() || mem_id == raw_id) continue;
        if (!is_public_verifiable_record(rec)) continue;
        const bool is_ep = rec.system.template_id == "episode";
        std::string snippet = is_ep
            ? store_.render_record(rec, memoria::RenderMode::Compact)
            : rec.llm_content.value("text", std::string());
        if (snippet.empty()) snippet = full_record_text(rec);
        out.push_back({
            (is_ep ? "ep:" : "") + mem_id,
            is_ep ? "episode" : "atomic",
            truncate_utf8_safe(snippet, snippet_cap),
            rec.system.epistemic == memoria::EpistemicLevel::None
                ? "user_fact"
                : memoria::epistemic_name(rec.system.epistemic),
            "public",
            1.0f / static_cast<float>(node.depth + 1),
            snippet.size() > snippet_cap
        });
    }
    return out;
}

bool MemoryRetriever::has_any_memory(const std::string& session_id) const {
    if (ledger_ && !ledger_->list_session_history(session_id, /*include_private=*/false).empty()) {
        return true;
    }
    if (store_.active_episode_count() > 0) return true;
    const auto st = store_.stats();
    for (const auto& sec : retrieval_cfg_.atomic.sectors) {
        if (auto it = st.count_by_sector.find(sec); it != st.count_by_sector.end() && it->second > 0) {
            return true;
        }
    }
    return false;
}

} // namespace simulacrum::agent
