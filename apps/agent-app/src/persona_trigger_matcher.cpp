#include "agent/persona_trigger_matcher.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>

namespace simulacrum::agent {

namespace {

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

bool is_sep(unsigned char c) {
    if (c >= 0x80) return false;
    return !std::isalnum(c) && c != '_';
}

bool contains_phrase_boundary(const std::string& lower_text, const std::string& lower_phrase) {
    if (lower_phrase.empty() || lower_text.size() < lower_phrase.size()) return false;
    size_t pos = 0;
    while ((pos = lower_text.find(lower_phrase, pos)) != std::string::npos) {
        const bool left_ok = (pos == 0) || is_sep(static_cast<unsigned char>(lower_text[pos - 1]));
        const bool right_ok = (pos + lower_phrase.size() >= lower_text.size()) ||
                              is_sep(static_cast<unsigned char>(lower_text[pos + lower_phrase.size()]));
        if (left_ok && right_ok) return true;
        ++pos;
    }
    return false;
}

std::string make_key(const std::string& kind, const std::string& tag) {
    return kind + "::" + tag;
}

std::string fnv1a64_hex(const std::string& data) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : data) {
        h ^= c;
        h *= 1099511628211ull;
    }
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "fnv1a64:" << std::hex << std::setw(16) << std::setfill('0') << h;
    return oss.str();
}

} // namespace

PersonaTriggerMatcher::PersonaTriggerMatcher(PersonaStore* store, AgentDebugLogger* logger)
    : store_(store), logger_(logger) {}

void PersonaTriggerMatcher::configure(PersonaStore* store,
                                      intent::EmbeddingAdapter::Ptr embedder,
                                      const std::string& proto_cache_path,
                                      AgentDebugLogger* logger) {
    store_            = store;
    embedder_         = std::move(embedder);
    proto_cache_path_ = proto_cache_path;
    if (logger) logger_ = logger;
}

std::string PersonaTriggerMatcher::rules_signature(
        const std::vector<PersonaTriggerRule>& rules,
        const intent::EmbeddingAdapter::Ptr& embedder) {
    std::ostringstream canon;
    canon.imbue(std::locale::classic());
    canon << "pm-v2|" << (embedder ? embedder->identity_fingerprint() : "no-embed") << "|";

    std::vector<std::string> lines;
    for (const auto& r : rules) {
        if (r.trigger_kind != "intent" && r.trigger_kind != "reaction") continue;
        std::ostringstream line;
        line.imbue(std::locale::classic());
        line << r.trigger_kind << "|" << r.tag << "|" << r.context_flag << "|"
             << std::fixed << std::setprecision(6) << r.valence_target << "|"
             << r.arousal_target << "|" << r.satisfaction_delta << "|"
             << (r.block_opposite ? 1 : 0) << "|" << r.priority << "|"
             << plutchik_emotion_name(r.target_emotion) << "|"
             << emotion_intensity_name(r.target_intensity) << "|";
        for (const auto& e : r.trigger_examples) line << "E:" << trim_ws(e) << ",";
        for (const auto& n : r.negative_examples) line << "N:" << trim_ws(n) << ",";
        lines.push_back(line.str());
    }
    std::sort(lines.begin(), lines.end());
    for (const auto& l : lines) canon << l << "\n";
    return fnv1a64_hex(canon.str());
}

bool PersonaTriggerMatcher::reload() {
    recognizer_.reset();
    cached_rules_.clear();
    loaded_ = false;

    if (!store_ || !store_->is_open()) return false;

    cached_rules_ = store_->list_triggers();
    loaded_       = true;

    // Kumpulkan trigger_examples & negative_examples per pasangan (kind, tag)
    // untuk membangun IntentDefinitionSet secara dinamis dari SQLite.
    struct AggBucket {
        std::string              kind;
        std::string              tag;
        std::set<std::string>    examples;
        std::set<std::string>    negatives;
    };

    std::map<std::string, AggBucket> buckets;
    for (const auto& r : cached_rules_) {
        if (r.trigger_kind != "intent" && r.trigger_kind != "reaction") continue;
        if (r.trigger_examples.empty()) continue;

        const std::string key = make_key(r.trigger_kind, r.tag);
        auto& b = buckets[key];
        b.kind = r.trigger_kind;
        b.tag  = r.tag;
        for (const auto& ex : r.trigger_examples) {
            const std::string clean = trim_ws(ex);
            if (!clean.empty()) b.examples.insert(clean);
        }
        for (const auto& neg : r.negative_examples) {
            const std::string clean = trim_ws(neg);
            if (!clean.empty()) b.negatives.insert(clean);
        }
    }

    if (buckets.empty() || !embedder_ || !embedder_->ready()) {
        if (logger_ && logger_->enabled()) {
            logger_->log(LogTag::Persona,
                         "trigger_matcher reload mode=lexical rules=" + std::to_string(cached_rules_.size()));
        }
        return true;
    }

    auto defs = std::make_shared<intent::IntentDefinitionSet>();
    defs->default_threshold = 0.34f;
    defs->default_top_k     = 8;
    defs->emit_diagnostics  = false;
    defs->preprocessing.clause_split.enabled           = true;
    defs->preprocessing.clause_split.include_full_text = true;
    defs->preprocessing.clause_split.max_clauses       = 6;
    defs->preprocessing.clause_split.connectors        = {
        "lalu", "kemudian", "terus", "tapi", "tetapi", "namun", "dan", "then"
    };
    defs->preprocessing.multi_question.evaluate_per_unit = false;

    defs->calibration.centering = true;
    // Background murni netral (tidak mengandung kata "jelaskan" agar tidak membias intent explanation)
    defs->calibration.background_examples = {
        "hari ini cuaca cukup cerah dan tenang",
        "meja dan kursi tertata rapi di ruangan",
        "jadwal perjalanan kereta berangkat tepat waktu"
    };

    for (const auto& [key, b] : buckets) {
        if (b.examples.empty()) continue;
        intent::IntentDefinition d;
        d.key       = key;
        d.role      = b.kind; // "intent" | "reaction"
        d.threshold = (b.kind == "reaction") ? 0.34f : 0.34f;
        d.examples.assign(b.examples.begin(), b.examples.end());
        d.negative_examples.assign(b.negatives.begin(), b.negatives.end());
        d.stage = 0;
        defs->evaluation_order.push_back(defs->intents.size());
        defs->intents.push_back(std::move(d));
    }

    if (defs->intents.empty()) return true;

    auto rec = std::make_shared<intent::IntentRecognizer>(embedder_, defs);

    // Cache prototype otomatis invalid saat aturan DB atau fingerprint embedder berubah.
    const std::string signature = rules_signature(cached_rules_, embedder_);
    const std::string sig_path  = proto_cache_path_.empty() ? "" : proto_cache_path_ + ".sig";
    bool cache_valid = false;
    if (!proto_cache_path_.empty()) {
        std::ifstream sf(sig_path, std::ios::binary);
        if (sf) {
            std::ostringstream ss;
            ss << sf.rdbuf();
            cache_valid = (trim_ws(ss.str()) == signature);
        }
        if (cache_valid) cache_valid = rec->load_prototypes(proto_cache_path_);
    }

    bool ok = cache_valid;
    if (!ok) {
        ok = rec->build_prototypes();
        if (ok && !proto_cache_path_.empty()) {
            (void)rec->save_prototypes(proto_cache_path_);
            std::ofstream sf(sig_path, std::ios::binary | std::ios::trunc);
            if (sf) sf << signature << "\n";
        }
    }

    if (ok && rec->classifier().has_prototypes()) {
        recognizer_ = std::move(rec);
        if (logger_ && logger_->enabled()) {
            logger_->log(LogTag::Persona,
                         "trigger_matcher reload mode=embedding cache=" +
                         std::string(cache_valid ? "hit" : "rebuilt") +
                         " prototypes=" + std::to_string(recognizer_->classifier().prototype_count()));
        }
    } else if (logger_ && logger_->enabled()) {
        logger_->log(LogTag::Persona, "trigger_matcher fallback ke mode=lexical");
    }

    return true;
}

MatchedTrigger PersonaTriggerMatcher::fallback_match_kind(const std::string& lower_input,
                                                          const std::string& kind,
                                                          const std::string& context_flag) const {
    MatchedTrigger best;
    int best_priority = -1000000;

    for (const auto& r : cached_rules_) {
        if (r.trigger_kind != kind) continue;
        if (!r.context_flag.empty() && r.context_flag != context_flag) continue;

        bool neg_hit = false;
        for (const auto& neg : r.negative_examples) {
            if (contains_phrase_boundary(lower_input, ascii_lower(trim_ws(neg)))) {
                neg_hit = true;
                break;
            }
        }
        if (neg_hit) continue;

        size_t best_len = 0;
        for (const auto& ex : r.trigger_examples) {
            const std::string lex = ascii_lower(trim_ws(ex));
            if (contains_phrase_boundary(lower_input, lex)) {
                best_len = std::max(best_len, lex.size());
            }
        }
        if (best_len == 0) continue;

        const float score = std::min(1.0f, 0.55f + 0.02f * static_cast<float>(best_len));
        const int eff_prio = r.priority + (!r.context_flag.empty() ? 100 : 0);

        if (!best.matched || eff_prio > best_priority ||
            (eff_prio == best_priority && score > best.confidence)) {
            best.matched    = true;
            best.tag        = r.tag;
            best.confidence = score;
            best.rule       = r;
            best_priority   = eff_prio;
        }
    }
    return best;
}

PersonaTriggerMatchResult PersonaTriggerMatcher::match(const std::string& user_input,
                                                       const std::string& context_flag) const {
    const auto t0 = std::chrono::steady_clock::now();
    PersonaTriggerMatchResult out;
    const std::string trimmed = trim_ws(user_input);
    if (!loaded_ || trimmed.empty() || !store_) return out;

    const std::string lower = ascii_lower(trimmed);

    std::string top_i_cand = "-";
    float       top_i_score = 0.0f;
    std::string top_r_cand = "-";
    float       top_r_score = 0.0f;

    if (recognizer_) {
        out.used_embeddings = true;
        intent::IntentQuery q;
        q.text  = trimmed;
        q.top_k = 8;
        const auto res = recognizer_->process(q);

        for (const auto& m : res.matches) {
            if (m.role == "intent") {
                const std::string tag = m.key.size() > 8 ? m.key.substr(8) : m.key;
                if (top_i_cand == "-" || m.score > top_i_score) {
                    top_i_cand = tag;
                    top_i_score = m.score;
                }
                if (m.accepted && !out.intent.matched) {
                    if (auto rule = store_->find_best_trigger("intent", tag, context_flag)) {
                        out.intent.matched    = true;
                        out.intent.tag        = tag;
                        out.intent.confidence = m.score;
                        out.intent.rule       = *rule;
                    }
                }
            } else if (m.role == "reaction") {
                const std::string tag = m.key.size() > 10 ? m.key.substr(10) : m.key;
                if (top_r_cand == "-" || m.score > top_r_score) {
                    top_r_cand = tag;
                    top_r_score = m.score;
                }
                if (m.accepted && !out.reaction.matched) {
                    if (auto rule = store_->find_best_trigger("reaction", tag, context_flag)) {
                        out.reaction.matched    = true;
                        out.reaction.tag        = tag;
                        out.reaction.confidence = m.score;
                        out.reaction.rule       = *rule;
                    }
                }
            }
        }
    }

    // Fallback frase deterministik bila jalur embedding belum mendeteksi (atau sedang nonaktif)
    if (!out.intent.matched) {
        out.intent = fallback_match_kind(lower, "intent", context_flag);
    }
    if (!out.reaction.matched) {
        out.reaction = fallback_match_kind(lower, "reaction", context_flag);
    }

    out.elapsed_ms = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - t0).count();

    if (logger_ && logger_->enabled()) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "trigger_match mode=" << (out.used_embeddings ? "emb+lex" : "lex")
            << " intent=" << (out.intent.matched ? out.intent.tag : "-")
            << "(" << std::fixed << std::setprecision(2) << out.intent.confidence << ")"
            << " reaction=" << (out.reaction.matched ? out.reaction.tag : "-")
            << "(" << out.reaction.confidence << ")"
            << " [top_i=" << top_i_cand << ":" << top_i_score
            << " top_r=" << top_r_cand << ":" << top_r_score << "] "
            << std::setprecision(1) << out.elapsed_ms << "ms";
        logger_->log(LogTag::Persona, oss.str());
    }

    return out;
}

} // namespace simulacrum::agent
