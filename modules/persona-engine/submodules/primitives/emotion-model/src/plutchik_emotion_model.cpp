#include "emotion-model/plutchik_emotion_model.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::emotion {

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

void push_unique_tag(std::vector<std::string>& list, const std::string& tag) {
    if (tag.empty() || tag == "neutral") return;
    if (std::find(list.begin(), list.end(), tag) == list.end()) {
        list.push_back(tag);
    }
}

bool contains_tag(const std::vector<std::string>& list, const std::string& tag) {
    return std::find(list.begin(), list.end(), tag) != list.end();
}

void resolve_signal_va(const EmotionSignal& sig, PlutchikEmotion em, PlutchikIntensity in,
                       float& v_out, float& a_out) {
    plutchik_default_va(em, in, v_out, a_out);
    if (auto it = sig.target_dimensions.find("valence"); it != sig.target_dimensions.end()) {
        v_out = std::clamp(it->second, -1.0f, 1.0f);
    }
    if (auto it = sig.target_dimensions.find("arousal"); it != sig.target_dimensions.end()) {
        a_out = std::clamp(it->second, 0.0f, 1.0f);
    }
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

const char* plutchik_intensity_name(PlutchikIntensity i) {
    switch (i) {
        case PlutchikIntensity::Low:    return "low";
        case PlutchikIntensity::Medium: return "medium";
        case PlutchikIntensity::High:   return "high";
    }
    return "low";
}

bool parse_plutchik_intensity(const std::string& s, PlutchikIntensity& out) {
    const std::string l = ascii_lower(s);
    if (l == "low")    { out = PlutchikIntensity::Low;    return true; }
    if (l == "medium") { out = PlutchikIntensity::Medium; return true; }
    if (l == "high")   { out = PlutchikIntensity::High;   return true; }
    return false;
}

const char* plutchik_specific_label(PlutchikEmotion e, PlutchikIntensity i) {
    switch (e) {
        case PlutchikEmotion::Neutral:
            return "neutral";
        case PlutchikEmotion::Joy:
            return i == PlutchikIntensity::Low ? "serenity" : (i == PlutchikIntensity::High ? "ecstasy" : "joy");
        case PlutchikEmotion::Trust:
            return i == PlutchikIntensity::Low ? "acceptance" : (i == PlutchikIntensity::High ? "admiration" : "trust");
        case PlutchikEmotion::Fear:
            return i == PlutchikIntensity::Low ? "apprehension" : (i == PlutchikIntensity::High ? "terror" : "fear");
        case PlutchikEmotion::Surprise:
            return i == PlutchikIntensity::Low ? "distraction" : (i == PlutchikIntensity::High ? "amazement" : "surprise");
        case PlutchikEmotion::Sadness:
            return i == PlutchikIntensity::Low ? "pensiveness" : (i == PlutchikIntensity::High ? "grief" : "sadness");
        case PlutchikEmotion::Disgust:
            return i == PlutchikIntensity::Low ? "boredom" : (i == PlutchikIntensity::High ? "loathing" : "disgust");
        case PlutchikEmotion::Anger:
            return i == PlutchikIntensity::Low ? "annoyance" : (i == PlutchikIntensity::High ? "rage" : "anger");
        case PlutchikEmotion::Anticipation:
            return i == PlutchikIntensity::Low ? "interest" : (i == PlutchikIntensity::High ? "vigilance" : "anticipation");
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

void plutchik_default_va(PlutchikEmotion e, PlutchikIntensity i,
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
    const float scale = (i == PlutchikIntensity::Low) ? 0.65f
                      : (i == PlutchikIntensity::High ? 1.25f : 1.0f);
    valence_out = std::clamp(v * scale, -1.0f, 1.0f);
    arousal_out = std::clamp(a * scale, 0.05f, 1.0f);
}

std::string PlutchikEmotionModel::display_label(const EmotionState& state) const {
    PlutchikEmotion em = PlutchikEmotion::Neutral;
    PlutchikIntensity in = PlutchikIntensity::Low;
    if (!parse_plutchik_emotion(state.primary_tag, em)) return state.primary_tag;
    (void)parse_plutchik_intensity(state.intensity, in);
    return plutchik_specific_label(em, in);
}

EmotionState PlutchikEmotionModel::make_baseline(const EmotionPolicy& policy, int64_t now_ms) const {
    PlutchikEmotion em = PlutchikEmotion::Neutral;
    PlutchikIntensity in = PlutchikIntensity::Low;
    (void)parse_plutchik_emotion(policy.baseline_tag, em);
    (void)parse_plutchik_intensity(policy.baseline_intensity, in);

    float v = 0.0f, a = 0.25f;
    plutchik_default_va(em, in, v, a);

    EmotionState st;
    st.model_id           = "plutchik";
    st.primary_tag        = plutchik_emotion_name(em);
    st.intensity          = plutchik_intensity_name(in);
    st.dimensions         = {{"valence", v}, {"arousal", a}};
    st.model_data         = {{"high_cooldown_remaining", 0}};
    st.last_updated_at_ms = now_ms;
    return st;
}

float PlutchikEmotionModel::tag_similarity(const std::string& tag_a, const std::string& tag_b) const {
    const std::string la = ascii_lower(tag_a);
    const std::string lb = ascii_lower(tag_b);
    if (la == lb) return 1.0f;

    PlutchikEmotion ea = PlutchikEmotion::Neutral;
    PlutchikEmotion eb = PlutchikEmotion::Neutral;
    if (!parse_plutchik_emotion(la, ea) || !parse_plutchik_emotion(lb, eb)) return 0.0f;

    if (ea == PlutchikEmotion::Neutral || eb == PlutchikEmotion::Neutral) return 0.25f;
    const int dist = plutchik_wheel_distance(ea, eb);
    if (dist == 1) return 0.72f;  // tetangga 45°
    if (dist == 2) return 0.35f;  // 90°
    if (dist == 3) return 0.10f;  // 135°
    if (dist == 4) return -1.0f;  // lawan 180°
    return 0.0f;
}

EmotionStepResult PlutchikEmotionModel::step(const EmotionState& current,
                                             const EmotionStepInput& in,
                                             const EmotionPolicy& policy) const {
    EmotionStepResult res;
    res.previous = current;

    PlutchikEmotion base_em = PlutchikEmotion::Neutral;
    PlutchikIntensity base_in = PlutchikIntensity::Low;
    (void)parse_plutchik_emotion(policy.baseline_tag, base_em);
    (void)parse_plutchik_intensity(policy.baseline_intensity, base_in);

    PlutchikEmotion cur_em = base_em;
    PlutchikIntensity cur_in = base_in;
    (void)parse_plutchik_emotion(current.primary_tag, cur_em);
    (void)parse_plutchik_intensity(current.intensity, cur_in);

    float cur_v = 0.0f, cur_a = 0.25f;
    plutchik_default_va(cur_em, cur_in, cur_v, cur_a);
    cur_v = std::clamp(current.dimension("valence", cur_v), -1.0f, 1.0f);
    cur_a = std::clamp(current.dimension("arousal", cur_a), 0.0f, 1.0f);

    int high_cd = 0;
    if (current.model_data.is_object() && current.model_data.contains("high_cooldown_remaining") &&
        current.model_data["high_cooldown_remaining"].is_number_integer()) {
        high_cd = std::max(0, current.model_data["high_cooldown_remaining"].get<int>());
    }

    // 1. Idle decay setelah jeda panjang
    const bool idle_expired =
        (policy.idle_decay_sec > 0 && current.last_updated_at_ms > 0 && in.now_ms > 0 &&
         (in.now_ms - current.last_updated_at_ms) >= policy.idle_decay_sec * 1000);
    if (in.force_idle_decay || idle_expired) {
        cur_em  = base_em;
        cur_in  = base_in;
        high_cd = 0;
        plutchik_default_va(cur_em, cur_in, cur_v, cur_a);
        res.idle_decayed = true;
    }

    // 2. Target dominan: reaction mengendalikan arah & valence; intent menyumbang arousal & fallback
    const bool has_reaction = in.reaction.active;
    const bool has_intent   = in.intent.active;

    PlutchikEmotion   target_em = base_em;
    PlutchikIntensity target_in = base_in;
    float target_v = 0.0f, target_a = 0.30f;
    plutchik_default_va(target_em, target_in, target_v, target_a);

    if (has_reaction) {
        (void)parse_plutchik_emotion(in.reaction.target_tag, target_em);
        (void)parse_plutchik_intensity(in.reaction.target_intensity, target_in);
        resolve_signal_va(in.reaction, target_em, target_in, target_v, target_a);
        if (has_intent) {
            PlutchikEmotion i_em = base_em;
            PlutchikIntensity i_in = base_in;
            (void)parse_plutchik_emotion(in.intent.target_tag, i_em);
            (void)parse_plutchik_intensity(in.intent.target_intensity, i_in);
            float iv = 0.0f, ia = 0.35f;
            resolve_signal_va(in.intent, i_em, i_in, iv, ia);
            target_a = std::clamp(0.65f * target_a + 0.35f * ia, 0.0f, 1.0f);
        }
    } else if (has_intent) {
        (void)parse_plutchik_emotion(in.intent.target_tag, target_em);
        (void)parse_plutchik_intensity(in.intent.target_intensity, target_in);
        resolve_signal_va(in.intent, target_em, target_in, target_v, target_a);
    }

    // 3. Blokir emosi lawan (180°) + Friction Grounding
    const bool any_friction = (has_reaction && in.reaction.is_friction) ||
                              (has_intent && in.intent.is_friction);
    if (has_reaction && in.reaction.block_opposite) {
        PlutchikEmotion r_em = PlutchikEmotion::Neutral;
        if (parse_plutchik_emotion(in.reaction.target_tag, r_em)) {
            push_unique_tag(res.blocked_tags, plutchik_emotion_name(plutchik_opposite(r_em)));
        }
    }
    if (has_intent && in.intent.block_opposite) {
        PlutchikEmotion i_em = PlutchikEmotion::Neutral;
        if (parse_plutchik_emotion(in.intent.target_tag, i_em)) {
            push_unique_tag(res.blocked_tags, plutchik_emotion_name(plutchik_opposite(i_em)));
        }
    }
    if (policy.enforce_friction_grounding && any_friction) {
        res.friction_grounded = true;
        push_unique_tag(res.blocked_tags, plutchik_emotion_name(plutchik_opposite(target_em)));
        push_unique_tag(res.blocked_tags, "joy");

        if (contains_tag(res.blocked_tags, plutchik_emotion_name(target_em))) {
            target_em = PlutchikEmotion::Trust;
            target_in = PlutchikIntensity::Low;
            plutchik_default_va(target_em, target_in, target_v, target_a);
        }
    }

    // 4. Blending kontinu V-A dengan inertia
    const bool prev_is_blocked = contains_tag(res.blocked_tags, plutchik_emotion_name(cur_em));
    float alpha = std::clamp(policy.inertia_weight, 0.0f, 0.9f);
    if (prev_is_blocked) alpha *= 0.25f;

    const float surf_delta  = std::clamp(in.surface_arousal_delta, -0.25f, 0.25f);
    const float new_valence = std::clamp(alpha * cur_v + (1.0f - alpha) * target_v, -1.0f, 1.0f);
    const float new_arousal = std::clamp(alpha * cur_a + (1.0f - alpha) * target_a + surf_delta, 0.0f, 1.0f);

    // 5. Anti-Lompatan 180° Roda Plutchik
    PlutchikEmotion   next_em = target_em;
    PlutchikIntensity next_in = target_in;
    if (plutchik_are_opposites(cur_em, target_em)) {
        res.opposite_jump_damped = true;
        if (prev_is_blocked || res.friction_grounded) {
            if (next_in == PlutchikIntensity::High) next_in = PlutchikIntensity::Medium;
        } else {
            if (cur_in == PlutchikIntensity::High) {
                next_em = PlutchikEmotion::Neutral;
                next_in = PlutchikIntensity::Low;
            } else {
                next_in = PlutchikIntensity::Low;
            }
        }
    }

    if (next_em != PlutchikEmotion::Neutral) {
        if (surf_delta >= 0.15f && next_in == PlutchikIntensity::Low && new_arousal >= 0.65f) {
            next_in = PlutchikIntensity::Medium;
        } else if (surf_delta <= -0.15f && next_in == PlutchikIntensity::High) {
            next_in = PlutchikIntensity::Medium;
        }
    } else {
        next_in = PlutchikIntensity::Low;
    }

    // 6. Cooldown intensitas High (anti over-acting)
    const int cfg_cd = std::max(0, policy.high_intensity_cooldown);
    if (next_in == PlutchikIntensity::High) {
        if (high_cd > 0) {
            next_in = PlutchikIntensity::Medium;
            res.high_cooldown_clamped = true;
            --high_cd;
        } else {
            high_cd = cfg_cd;
        }
    } else if (high_cd > 0) {
        --high_cd;
    }

    // 7. Susun state baru
    EmotionState next = current;
    next.model_id           = "plutchik";
    next.primary_tag        = plutchik_emotion_name(next_em);
    next.intensity          = plutchik_intensity_name(next_in);
    next.dimensions["valence"] = new_valence;
    next.dimensions["arousal"] = new_arousal;
    if (!next.model_data.is_object()) next.model_data = nlohmann::json::object();
    next.model_data["high_cooldown_remaining"] = high_cd;
    next.turn_counter       = current.turn_counter + 1;
    if (in.now_ms > 0) next.last_updated_at_ms = in.now_ms;

    res.current       = std::move(next);
    res.display_label = plutchik_specific_label(next_em, next_in);

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << plutchik_specific_label(cur_em, cur_in)
        << " -> " << res.display_label
        << " (" << res.current.primary_tag << "/" << res.current.intensity << ")"
        << " v=" << std::fixed << std::setprecision(2) << new_valence
        << " a=" << new_arousal;
    if (has_reaction) oss << " react=" << in.reaction.source_tag;
    if (has_intent)   oss << " intent=" << in.intent.source_tag;
    if (!res.blocked_tags.empty()) {
        oss << " blocked=[";
        for (size_t i = 0; i < res.blocked_tags.size(); ++i) {
            if (i > 0) oss << ",";
            oss << res.blocked_tags[i];
        }
        oss << "]";
    }
    if (res.idle_decayed)          oss << " [idle_decay]";
    if (res.opposite_jump_damped)  oss << " [180_damped]";
    if (res.high_cooldown_clamped) oss << " [high_clamped]";
    if (res.friction_grounded)     oss << " [friction_ground]";
    res.reason = oss.str();

    return res;
}

} // namespace simulacrum::emotion