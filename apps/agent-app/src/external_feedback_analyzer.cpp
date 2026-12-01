#include "agent/external_feedback_analyzer.hpp"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <locale>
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

EmotionSignalTarget rule_to_signal(const PersonaTriggerRule& r, bool is_friction) {
    EmotionSignalTarget s;
    s.active         = true;
    s.tag            = r.tag;
    s.emotion        = r.target_emotion;
    s.intensity      = r.target_intensity;
    s.valence_target = r.valence_target;
    s.arousal_target = r.arousal_target;
    s.block_opposite = r.block_opposite;
    s.is_friction    = is_friction;
    return s;
}

} // namespace

ExternalFeedbackAnalyzer::ExternalFeedbackAnalyzer(const FeedbackAnalyzerConfig& cfg,
                                                   PersonaStore* store,
                                                   PersonaTriggerMatcher* matcher,
                                                   AgentDebugLogger* logger)
    : cfg_(cfg), store_(store), matcher_(matcher), logger_(logger) {}

void ExternalFeedbackAnalyzer::configure(const FeedbackAnalyzerConfig& cfg,
                                         PersonaStore* store,
                                         PersonaTriggerMatcher* matcher,
                                         AgentDebugLogger* logger) {
    cfg_     = cfg;
    store_   = store;
    matcher_ = matcher;
    if (logger) logger_ = logger;
}

bool ExternalFeedbackAnalyzer::is_friction_tag(const std::string& tag, float satisfaction_delta) {
    if (satisfaction_delta <= -0.20f) return true;
    return tag == "user.correction" ||
           tag == "user.confusion" ||
           tag == "user.frustration" ||
           tag == "user.tone_request" ||
           tag == "sys.repeat_question";
}

float ExternalFeedbackAnalyzer::compute_surface_arousal_delta(const std::string& text) {
    const std::string trimmed = trim_ws(text);
    if (trimmed.empty()) return 0.0f;
    const std::string low = ascii_lower(trimmed);

    float delta = 0.0f;

    // Tanda seru / tanda tanya beruntun
    if (trimmed.find("!!") != std::string::npos) delta += 0.14f;
    if (trimmed.find("??") != std::string::npos) delta += 0.10f;

    // Rasio huruf kapital tinggi (indikasi penekanan / emosi kuat)
    size_t alpha_cnt = 0, upper_cnt = 0;
    for (unsigned char c : trimmed) {
        if (std::isalpha(c)) {
            ++alpha_cnt;
            if (std::isupper(c)) ++upper_cnt;
        }
    }
    if (alpha_cnt >= 6 && (static_cast<float>(upper_cnt) / static_cast<float>(alpha_cnt)) >= 0.70f) {
        delta += 0.15f;
    }

    // Tawa ekspresif
    if (low.find("wkwk") != std::string::npos ||
        low.find("haha") != std::string::npos ||
        low.find("hehe") != std::string::npos ||
        low.find("lmao") != std::string::npos) {
        delta += 0.10f;
    }

    // Respon datar / lesu
    static const std::vector<std::string> low_energy = {
        "yaudah", "ya sudah", "hmm", "hmmm", "terserah", "entahlah", "..."
    };
    if (trimmed.size() <= 16) {
        for (const auto& cue : low_energy) {
            if (low == cue || low.find(cue) != std::string::npos) {
                delta -= 0.12f;
                break;
            }
        }
    }

    return std::clamp(delta, -0.25f, 0.25f);
}

ExternalFeedbackReport ExternalFeedbackAnalyzer::analyze(
        const FeedbackAnalysisInput& input,
        memory::MemoryEmbeddingAdapter* embedder) const {
    ExternalFeedbackReport rep;
    rep.emotion_input.now_ms = input.now_ms;

    // =========================================================================
    // LAPIS A — DETEKSI SEMANTIK / FRASE DARI persona_triggers
    // =========================================================================
    if (matcher_ && matcher_->is_ready()) {
        rep.trigger_match = matcher_->match(input.user_input, input.context_flag);
    }

    // =========================================================================
    // LAPIS B — SINYAL RELASIONAL ANTAR-GILIRAN & SURFACE ENERGY CUES
    // =========================================================================
    if (input.prev_turn_at_ms > 0 && input.now_ms >= input.prev_turn_at_ms) {
        const int64_t elapsed_ms = input.now_ms - input.prev_turn_at_ms;
        if (cfg_.idle_decay_sec > 0 && elapsed_ms >= cfg_.idle_decay_sec * 1000) {
            rep.is_long_pause = true;
        } else if (cfg_.quick_reply_max_sec > 0 && elapsed_ms <= cfg_.quick_reply_max_sec * 1000) {
            rep.is_quick_reply = true;
        }
    }

    rep.surface_arousal_delta = compute_surface_arousal_delta(input.user_input);
    if (rep.is_quick_reply && rep.surface_arousal_delta >= 0.0f) {
        rep.surface_arousal_delta = std::min(0.25f, rep.surface_arousal_delta + 0.05f);
    }

    // Siapkan embedding bila tersedia (untuk repeat_question & followup_engaged)
    std::vector<float> cur_emb  = input.user_embedding;
    std::vector<float> prev_u   = input.prev_user_embedding;
    std::vector<float> prev_a   = input.prev_assistant_embedding;
    const bool has_embedder     = (embedder != nullptr && embedder->ready());

    if (!rep.is_long_pause && has_embedder) {
        if (cur_emb.empty() && !input.user_input.empty()) cur_emb = embedder->embed(input.user_input);
        if (prev_u.empty() && !input.prev_user_text.empty()) prev_u = embedder->embed(input.prev_user_text);
        if (prev_a.empty() && !input.prev_assistant_text.empty()) prev_a = embedder->embed(input.prev_assistant_text);
    }

    // 1. Deteksi pengulangan pertanyaan (sys.repeat_question)
    if (!rep.is_long_pause && input.user_input.size() >= 8 && input.prev_user_text.size() >= 8) {
        const float lex    = PersonaStore::lexical_jaccard(input.user_input, input.prev_user_text);
        const bool use_cos = !cur_emb.empty() && cur_emb.size() == prev_u.size();
        rep.repeat_similarity = use_cos
                                    ? PersonaStore::cosine_similarity(cur_emb, prev_u)
                                    : lex;
        if (use_cos) {
            if (rep.repeat_similarity >= 0.93f ||
                (rep.repeat_similarity >= cfg_.repeat_question_cosine_threshold &&
                 lex >= cfg_.repeat_question_lexical_min)) {
                rep.is_repeat_question = true;
            }
        } else if (lex >= cfg_.repeat_question_lexical_threshold) {
            rep.is_repeat_question = true;
        }
    }

    // 2. Cek apakah reaksi Lapis A bersifat friksi
    const bool reaction_is_friction =
        rep.trigger_match.reaction.matched &&
        is_friction_tag(rep.trigger_match.reaction.tag,
                        rep.trigger_match.reaction.rule.satisfaction_delta);
    rep.is_friction = reaction_is_friction || rep.is_repeat_question;

    // 3. Deteksi kelanjutan diskusi organik (sys.followup_engaged)
    //    Jangan anggap sapaan atau reaksi murni sebagai follow-up topik
    const bool is_greeting_intent =
        rep.trigger_match.intent.matched && rep.trigger_match.intent.tag == "greeting";
    const bool is_pure_reaction =
        rep.trigger_match.reaction.matched && !rep.trigger_match.intent.matched;

    if (!rep.is_long_pause && !rep.is_friction && !is_greeting_intent && !is_pure_reaction &&
        !input.prev_assistant_text.empty() && input.user_input.size() >= 10) {
        const float lex    = PersonaStore::lexical_jaccard(input.user_input, input.prev_assistant_text);
        const bool use_cos = !cur_emb.empty() && cur_emb.size() == prev_a.size();
        rep.followup_similarity = use_cos
                                      ? PersonaStore::cosine_similarity(cur_emb, prev_a)
                                      : lex;
        if (use_cos) {
            const bool in_band = (rep.followup_similarity >= cfg_.followup_cosine_min &&
                                  rep.followup_similarity <= cfg_.followup_cosine_max);
            if (in_band && (lex >= cfg_.followup_hybrid_lexical_min || rep.followup_similarity >= 0.82f)) {
                rep.is_followup_engaged = true;
            }
        } else if (lex >= cfg_.followup_lexical_min) {
            rep.is_followup_engaged = true;
        }
    }

    // =========================================================================
    // RESOLUSI TARGET EMOSI (reaction > intent) & ESTIMASI S_delayed
    // =========================================================================
    rep.emotion_input.force_idle_decay      = rep.is_long_pause;
    rep.emotion_input.surface_arousal_delta = rep.surface_arousal_delta;

    if (rep.trigger_match.intent.matched) {
        rep.resolved_intent_tag = rep.trigger_match.intent.tag;
        rep.is_greeting         = (rep.resolved_intent_tag == "greeting");
        const bool intent_fric  = is_friction_tag(rep.trigger_match.intent.tag,
                                                  rep.trigger_match.intent.rule.satisfaction_delta);
        rep.emotion_input.intent = rule_to_signal(rep.trigger_match.intent.rule, intent_fric);
    } else if (rep.trigger_match.reaction.matched) {
        rep.resolved_intent_tag = "casual";
    }

    if (rep.trigger_match.reaction.matched) {
        rep.emotion_input.reaction = rule_to_signal(rep.trigger_match.reaction.rule, reaction_is_friction);
    } else if (rep.is_repeat_question) {
        // Sinyal relasional repeat_question: cari aturan system_event di DB atau pakai default grounding
        if (store_ && store_->is_open()) {
            if (auto sys_rule = store_->find_best_trigger("system_event", "sys.repeat_question", input.context_flag)) {
                rep.emotion_input.reaction = rule_to_signal(*sys_rule, true);
            }
        }
        if (!rep.emotion_input.reaction.active) {
            EmotionSignalTarget fb;
            fb.active         = true;
            fb.tag            = "sys.repeat_question";
            fb.emotion        = PlutchikEmotion::Trust;
            fb.intensity      = EmotionIntensity::Low;
            fb.valence_target = 0.05f;
            fb.arousal_target = 0.45f;
            fb.block_opposite = true;
            fb.is_friction    = true;
            rep.emotion_input.reaction = fb;
        }
    } else if (rep.is_followup_engaged && !rep.emotion_input.intent.active) {
        if (store_ && store_->is_open()) {
            if (auto sys_rule = store_->find_best_trigger("system_event", "sys.followup_engaged", input.context_flag)) {
                rep.emotion_input.intent = rule_to_signal(*sys_rule, false);
            }
        }
    }

    // Estimasi S_delayed untuk mengevaluasi balasan AI sebelumnya (A_{t-1})
    if (!rep.is_long_pause && !input.prev_assistant_text.empty()) {
        rep.has_delayed_feedback = true;
        float score = 0.65f;
        if (rep.trigger_match.reaction.matched) {
            score += rep.trigger_match.reaction.rule.satisfaction_delta;
        }
        if (rep.is_repeat_question)  score -= 0.35f;
        if (rep.is_followup_engaged) score += 0.15f;
        rep.s_delayed = std::clamp(score, 0.0f, 1.0f);
    }

    if (logger_ && logger_->enabled()) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "feedback intent=" << rep.resolved_intent_tag
            << " react=" << (rep.emotion_input.reaction.active ? rep.emotion_input.reaction.tag : "-")
            << " repeat=" << (rep.is_repeat_question ? "true" : "false")
            << "(" << std::fixed << std::setprecision(2) << rep.repeat_similarity << ")"
            << " followup=" << (rep.is_followup_engaged ? "true" : "false")
            << "(" << rep.followup_similarity << ")"
            << " surf_a=" << rep.surface_arousal_delta
            << " s_delayed=" << (rep.has_delayed_feedback ? std::to_string(rep.s_delayed).substr(0, 4) : "skip");
        logger_->log(LogTag::Persona, oss.str());
    }

    return rep;
}

} // namespace simulacrum::agent
