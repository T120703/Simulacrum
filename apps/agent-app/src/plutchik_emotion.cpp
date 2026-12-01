#include "agent/plutchik_emotion.hpp"

#include <algorithm>
#include <cmath>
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

int wheel_index(PlutchikEmotion e) {
    const int v = static_cast<int>(e);
    return (v >= 1 && v <= 8) ? (v - 1) : -1;
}

PlutchikEmotion from_wheel_index(int idx) {
    const int norm = ((idx % 8) + 8) % 8;
    return static_cast<PlutchikEmotion>(norm + 1);
}

bool contains_emotion(const std::vector<PlutchikEmotion>& list, PlutchikEmotion e) {
    return std::find(list.begin(), list.end(), e) != list.end();
}

void push_unique_blocked(std::vector<PlutchikEmotion>& list, PlutchikEmotion e) {
    if (e == PlutchikEmotion::Neutral) return;
    if (!contains_emotion(list, e)) list.push_back(e);
}

} // namespace

const char* plutchik_emotion_name(PlutchikEmotion e) {
    switch (e) {
        case PlutchikEmotion::Neutral:      return "neutral";
        case PlutchikEmotion::Joy:          return "joy";
        case PlutchikEmotion::Trust:        return "trust";
        case PlutchikEmotion::Fear:         return "fear";
        case PlutchikEmotion::Surprise:     return "surprise";
        case PlutchikEmotion::Sadness:      return "sadness";
        case PlutchikEmotion::Disgust:      return "disgust";
        case PlutchikEmotion::Anger:        return "anger";
        case PlutchikEmotion::Anticipation: return "anticipation";
    }
    return "neutral";
}

bool parse_plutchik_emotion(const std::string& s, PlutchikEmotion& out) {
    const std::string l = ascii_lower(s);
    if (l == "neutral")      { out = PlutchikEmotion::Neutral;      return true; }
    if (l == "joy")          { out = PlutchikEmotion::Joy;          return true; }
    if (l == "trust")        { out = PlutchikEmotion::Trust;        return true; }
    if (l == "fear")         { out = PlutchikEmotion::Fear;         return true; }
    if (l == "surprise")     { out = PlutchikEmotion::Surprise;     return true; }
    if (l == "sadness")      { out = PlutchikEmotion::Sadness;      return true; }
    if (l == "disgust")      { out = PlutchikEmotion::Disgust;      return true; }
    if (l == "anger")        { out = PlutchikEmotion::Anger;        return true; }
    if (l == "anticipation") { out = PlutchikEmotion::Anticipation; return true; }
    return false;
}

const char* emotion_intensity_name(EmotionIntensity i) {
    switch (i) {
        case EmotionIntensity::Low:    return "low";
        case EmotionIntensity::Medium: return "medium";
        case EmotionIntensity::High:   return "high";
    }
    return "low";
}

bool parse_emotion_intensity(const std::string& s, EmotionIntensity& out) {
    const std::string l = ascii_lower(s);
    if (l == "low")    { out = EmotionIntensity::Low;    return true; }
    if (l == "medium") { out = EmotionIntensity::Medium; return true; }
    if (l == "high")   { out = EmotionIntensity::High;   return true; }
    return false;
}

const char* plutchik_specific_label(PlutchikEmotion e, EmotionIntensity i) {
    switch (e) {
        case PlutchikEmotion::Neutral:
            return "neutral";
        case PlutchikEmotion::Joy:
            return i == EmotionIntensity::Low ? "serenity" : (i == EmotionIntensity::High ? "ecstasy" : "joy");
        case PlutchikEmotion::Trust:
            return i == EmotionIntensity::Low ? "acceptance" : (i == EmotionIntensity::High ? "admiration" : "trust");
        case PlutchikEmotion::Fear:
            return i == EmotionIntensity::Low ? "apprehension" : (i == EmotionIntensity::High ? "terror" : "fear");
        case PlutchikEmotion::Surprise:
            return i == EmotionIntensity::Low ? "distraction" : (i == EmotionIntensity::High ? "amazement" : "surprise");
        case PlutchikEmotion::Sadness:
            return i == EmotionIntensity::Low ? "pensiveness" : (i == EmotionIntensity::High ? "grief" : "sadness");
        case PlutchikEmotion::Disgust:
            return i == EmotionIntensity::Low ? "boredom" : (i == EmotionIntensity::High ? "loathing" : "disgust");
        case PlutchikEmotion::Anger:
            return i == EmotionIntensity::Low ? "annoyance" : (i == EmotionIntensity::High ? "rage" : "anger");
        case PlutchikEmotion::Anticipation:
            return i == EmotionIntensity::Low ? "interest" : (i == EmotionIntensity::High ? "vigilance" : "anticipation");
    }
    return "neutral";
}

PlutchikEmotion plutchik_opposite(PlutchikEmotion e) {
    const int idx = wheel_index(e);
    if (idx < 0) return PlutchikEmotion::Neutral;
    return from_wheel_index(idx + 4);
}

bool plutchik_are_opposites(PlutchikEmotion a, PlutchikEmotion b) {
    return a != PlutchikEmotion::Neutral &&
           b != PlutchikEmotion::Neutral &&
           plutchik_opposite(a) == b;
}

std::pair<PlutchikEmotion, PlutchikEmotion> plutchik_neighbors(PlutchikEmotion e) {
    const int idx = wheel_index(e);
    if (idx < 0) return {PlutchikEmotion::Neutral, PlutchikEmotion::Neutral};
    return {from_wheel_index(idx - 1), from_wheel_index(idx + 1)};
}

int plutchik_wheel_distance(PlutchikEmotion a, PlutchikEmotion b) {
    const int ia = wheel_index(a);
    const int ib = wheel_index(b);
    if (ia < 0 || ib < 0) return -1;
    const int d = std::abs(ia - ib);
    return std::min(d, 8 - d);
}

void plutchik_default_va(PlutchikEmotion e, EmotionIntensity i,
                         float& valence_out, float& arousal_out) {
    float v = 0.0f;
    float a = 0.30f;
    switch (e) {
        case PlutchikEmotion::Neutral:      v =  0.00f; a = 0.25f; break;
        case PlutchikEmotion::Joy:          v =  0.75f; a = 0.60f; break;
        case PlutchikEmotion::Trust:        v =  0.60f; a = 0.35f; break;
        case PlutchikEmotion::Fear:         v = -0.65f; a = 0.75f; break;
        case PlutchikEmotion::Surprise:     v =  0.10f; a = 0.80f; break;
        case PlutchikEmotion::Sadness:      v = -0.70f; a = 0.25f; break;
        case PlutchikEmotion::Disgust:      v = -0.60f; a = 0.45f; break;
        case PlutchikEmotion::Anger:        v = -0.75f; a = 0.85f; break;
        case PlutchikEmotion::Anticipation: v =  0.40f; a = 0.65f; break;
    }

    const float scale = (i == EmotionIntensity::Low) ? 0.65f
                      : (i == EmotionIntensity::High ? 1.25f : 1.0f);
    valence_out = std::clamp(v * scale, -1.0f, 1.0f);
    arousal_out = std::clamp(a * scale, 0.05f, 1.0f);
}

EmotionStateMachine::EmotionStateMachine(const EmotionPolicy& policy,
                                         AgentDebugLogger* logger)
    : policy_(policy), logger_(logger) {
    reset_to_baseline(0);
}

void EmotionStateMachine::configure(const EmotionPolicy& policy, AgentDebugLogger* logger) {
    policy_ = policy;
    policy_.inertia_weight = std::clamp(policy_.inertia_weight, 0.0f, 0.9f);
    if (policy_.high_intensity_cooldown < 0) policy_.high_intensity_cooldown = 0;
    if (logger) logger_ = logger;
}

void EmotionStateMachine::restore(const EmotionState& state) {
    state_ = state;
    state_.valence = std::clamp(state_.valence, -1.0f, 1.0f);
    state_.arousal = std::clamp(state_.arousal, 0.0f, 1.0f);
    if (state_.high_cooldown_remaining < 0) state_.high_cooldown_remaining = 0;
}

void EmotionStateMachine::reset_to_baseline(int64_t now_ms) {
    state_.emotion                 = policy_.baseline_emotion;
    state_.intensity               = policy_.baseline_intensity;
    state_.high_cooldown_remaining = 0;
    plutchik_default_va(state_.emotion, state_.intensity, state_.valence, state_.arousal);
    if (now_ms > 0) state_.last_updated_at_ms = now_ms;
}

EmotionTransitionResult EmotionStateMachine::step(const EmotionTransitionInput& in) {
    EmotionTransitionResult res;
    res.previous = state_;

    // 1. Idle decay ke baseline setelah jeda panjang
    const bool idle_expired =
        (policy_.idle_decay_sec > 0 && state_.last_updated_at_ms > 0 && in.now_ms > 0 &&
         (in.now_ms - state_.last_updated_at_ms) >= policy_.idle_decay_sec * 1000);
    if (in.force_idle_decay || idle_expired) {
        state_.emotion                 = policy_.baseline_emotion;
        state_.intensity               = policy_.baseline_intensity;
        state_.high_cooldown_remaining = 0;
        plutchik_default_va(state_.emotion, state_.intensity, state_.valence, state_.arousal);
        res.idle_decayed = true;
    }

    // 2. Tentukan target dominan: reaction mengendalikan arah emosi & valence;
    //    intent menyumbang arousal & menjadi fallback jika reaction tidak aktif.
    const bool has_reaction = in.reaction.active;
    const bool has_intent   = in.intent.active;

    PlutchikEmotion  target_emotion   = policy_.baseline_emotion;
    EmotionIntensity target_intensity = policy_.baseline_intensity;
    float            target_valence   = 0.0f;
    float            target_arousal   = 0.30f;
    plutchik_default_va(target_emotion, target_intensity, target_valence, target_arousal);

    if (has_reaction) {
        target_emotion   = in.reaction.emotion;
        target_intensity = in.reaction.intensity;
        target_valence   = std::clamp(in.reaction.valence_target, -1.0f, 1.0f);
        target_arousal   = has_intent
                               ? std::clamp(0.65f * in.reaction.arousal_target +
                                            0.35f * in.intent.arousal_target, 0.0f, 1.0f)
                               : std::clamp(in.reaction.arousal_target, 0.0f, 1.0f);
    } else if (has_intent) {
        target_emotion   = in.intent.emotion;
        target_intensity = in.intent.intensity;
        target_valence   = std::clamp(in.intent.valence_target, -1.0f, 1.0f);
        target_arousal   = std::clamp(in.intent.arousal_target, 0.0f, 1.0f);
    }

    // 3. Flag blokir emosi lawan (180° di Roda Plutchik) + Friction Grounding
    const bool any_friction = (has_reaction && in.reaction.is_friction) ||
                              (has_intent && in.intent.is_friction);

    if (has_reaction && in.reaction.block_opposite) {
        push_unique_blocked(res.blocked_emotions, plutchik_opposite(in.reaction.emotion));
    }
    if (has_intent && in.intent.block_opposite) {
        push_unique_blocked(res.blocked_emotions, plutchik_opposite(in.intent.emotion));
    }
    if (policy_.enforce_friction_grounding && any_friction) {
        res.friction_grounded = true;
        push_unique_blocked(res.blocked_emotions, plutchik_opposite(target_emotion));
        push_unique_blocked(res.blocked_emotions, PlutchikEmotion::Joy);

        // Jika target sendiri ternyata termasuk emosi terblokir, jatuhkan ke acceptance (Trust/Low)
        if (contains_emotion(res.blocked_emotions, target_emotion)) {
            target_emotion   = PlutchikEmotion::Trust;
            target_intensity = EmotionIntensity::Low;
            plutchik_default_va(target_emotion, target_intensity, target_valence, target_arousal);
        }
    }

    // 4. Blending kontinu (Valence & Arousal) dengan Inertia
    const bool prev_is_blocked = contains_emotion(res.blocked_emotions, state_.emotion);
    float alpha = std::clamp(policy_.inertia_weight, 0.0f, 0.9f);
    if (prev_is_blocked) {
        // Putus inertia jika emosi lama kini diblokir oleh sinyal friksi/blokir lawan
        alpha *= 0.25f;
    }

    const float surf_delta  = std::clamp(in.surface_arousal_delta, -0.25f, 0.25f);
    const float new_valence = std::clamp(alpha * state_.valence + (1.0f - alpha) * target_valence, -1.0f, 1.0f);
    const float new_arousal = std::clamp(alpha * state_.arousal + (1.0f - alpha) * target_arousal + surf_delta, 0.0f, 1.0f);

    // 5. Resolusi kategori & intensitas + Anti-Lompatan Lawan 180° Roda Plutchik
    PlutchikEmotion  next_emotion   = target_emotion;
    EmotionIntensity next_intensity = target_intensity;

    if (plutchik_are_opposites(state_.emotion, target_emotion)) {
        res.opposite_jump_damped = true;
        if (prev_is_blocked || res.friction_grounded) {
            // Wajib keluar dari emosi lawan yang terblokir, tapi cegah langsung High
            if (next_intensity == EmotionIntensity::High) {
                next_intensity = EmotionIntensity::Medium;
            }
        } else {
            // Tanpa blokir paksa: tahan lompatan ekstrem 180°
            if (state_.intensity == EmotionIntensity::High) {
                next_emotion   = PlutchikEmotion::Neutral;
                next_intensity = EmotionIntensity::Low;
            } else {
                next_intensity = EmotionIntensity::Low;
            }
        }
    }

    // Modulasi intensitas ringan dari surface energy cues
    if (next_emotion != PlutchikEmotion::Neutral) {
        if (surf_delta >= 0.15f && next_intensity == EmotionIntensity::Low && new_arousal >= 0.65f) {
            next_intensity = EmotionIntensity::Medium;
        } else if (surf_delta <= -0.15f && next_intensity == EmotionIntensity::High) {
            next_intensity = EmotionIntensity::Medium;
        }
    } else {
        next_intensity = EmotionIntensity::Low;
    }

    // 6. Anti Over-Acting: Cooldown intensitas High
    if (next_intensity == EmotionIntensity::High) {
        if (state_.high_cooldown_remaining > 0) {
            next_intensity = EmotionIntensity::Medium;
            res.high_cooldown_clamped = true;
            --state_.high_cooldown_remaining;
        } else {
            state_.high_cooldown_remaining = policy_.high_intensity_cooldown;
        }
    } else if (state_.high_cooldown_remaining > 0) {
        --state_.high_cooldown_remaining;
    }

    // 7. Commit state baru
    state_.emotion   = next_emotion;
    state_.intensity = next_intensity;
    state_.valence   = new_valence;
    state_.arousal   = new_arousal;
    state_.turn_counter += 1;
    if (in.now_ms > 0) state_.last_updated_at_ms = in.now_ms;

    res.current = state_;

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << plutchik_specific_label(res.previous.emotion, res.previous.intensity)
        << " -> " << plutchik_specific_label(res.current.emotion, res.current.intensity)
        << " (" << plutchik_emotion_name(res.current.emotion) << "/"
        << emotion_intensity_name(res.current.intensity) << ")"
        << " v=" << std::fixed << std::setprecision(2) << res.current.valence
        << " a=" << res.current.arousal;
    if (has_reaction) oss << " react=" << in.reaction.tag;
    if (has_intent)   oss << " intent=" << in.intent.tag;
    if (!res.blocked_emotions.empty()) {
        oss << " blocked=[";
        for (size_t i = 0; i < res.blocked_emotions.size(); ++i) {
            if (i > 0) oss << ",";
            oss << plutchik_emotion_name(res.blocked_emotions[i]);
        }
        oss << "]";
    }
    if (res.idle_decayed)          oss << " [idle_decay]";
    if (res.opposite_jump_damped)  oss << " [180_damped]";
    if (res.high_cooldown_clamped) oss << " [high_clamped]";
    if (res.friction_grounded)     oss << " [friction_ground]";
    res.reason = oss.str();

    if (logger_ && logger_->enabled()) {
        logger_->log(LogTag::Emotion, res.reason);
    }

    return res;
}

} // namespace simulacrum::agent
