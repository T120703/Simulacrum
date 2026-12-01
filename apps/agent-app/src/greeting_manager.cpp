#include "agent/greeting_manager.hpp"

#include <chrono>
#include <ctime>
#include <sstream>

namespace simulacrum::agent {

const char* arrival_status_flag(ArrivalStatus s) {
    switch (s) {
        case ArrivalStatus::FirstTime:         return "first_time";
        case ArrivalStatus::ReturningSoon:     return "returning_soon";
        case ArrivalStatus::ReturningAfterGap: return "returning_after_gap";
    }
    return "first_time";
}

const char* arrival_status_label_id(ArrivalStatus s) {
    switch (s) {
        case ArrivalStatus::FirstTime:         return "pertemuan pertama";
        case ArrivalStatus::ReturningSoon:     return "lanjut percakapan singkat";
        case ArrivalStatus::ReturningAfterGap: return "kembali setelah jeda";
    }
    return "pertemuan pertama";
}

GreetingManager::GreetingManager(int64_t idle_gap_sec) : idle_gap_sec_(idle_gap_sec) {}

int GreetingManager::current_local_hour() {
    const std::time_t tt = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm_local{};
#if defined(_WIN32)
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    return tm_local.tm_hour;
}

GreetingContext GreetingManager::build_context(size_t total_past_turns,
                                               int64_t last_turn_at_ms,
                                               int64_t now_ms,
                                               const std::string& warm_topic_label,
                                               int override_hour) const {
    GreetingContext ctx;
    ctx.local_hour = (override_hour >= 0 && override_hour <= 23) ? override_hour : current_local_hour();

    if (ctx.local_hour >= 5 && ctx.local_hour <= 10) {
        ctx.time_flag     = "morning";
        ctx.time_label_id = "pagi";
    } else if (ctx.local_hour >= 11 && ctx.local_hour <= 14) {
        ctx.time_flag     = "afternoon";
        ctx.time_label_id = "siang";
    } else if (ctx.local_hour >= 15 && ctx.local_hour <= 18) {
        ctx.time_flag     = "evening";
        ctx.time_label_id = "sore";
    } else {
        ctx.time_flag     = "night";
        ctx.time_label_id = "malam";
    }

    if (total_past_turns == 0) {
        ctx.arrival = ArrivalStatus::FirstTime;
    } else if (idle_gap_sec_ > 0 && last_turn_at_ms > 0 && now_ms > last_turn_at_ms &&
               (now_ms - last_turn_at_ms) >= idle_gap_sec_ * 1000) {
        ctx.arrival = ArrivalStatus::ReturningAfterGap;
    } else {
        ctx.arrival          = ArrivalStatus::ReturningSoon;
        ctx.warm_topic_label = warm_topic_label;
    }
    ctx.arrival_flag = arrival_status_flag(ctx.arrival);
    return ctx;
}

StartupGreetingPlan GreetingManager::build_startup_plan(const PersonaStore* store,
                                                        const GreetingContext& ctx,
                                                        int64_t now_ms) const {
    StartupGreetingPlan plan;
    plan.context    = ctx;
    plan.intent_tag = "startup_greeting";

    plan.emotion_input.now_ms           = now_ms;
    plan.emotion_input.force_idle_decay = (ctx.arrival == ArrivalStatus::ReturningAfterGap);

    // Cari aturan startup_greeting di persona_triggers (prioritas: arrival_flag -> time_flag -> generic)
    std::optional<PersonaTriggerRule> rule;
    if (store && store->is_open()) {
        rule = store->find_best_trigger("system_event", "startup_greeting", ctx.arrival_flag);
        if (!rule) {
            rule = store->find_best_trigger("system_event", "startup_greeting", ctx.time_flag);
        }
        if (!rule) {
            rule = store->find_best_trigger("intent", "greeting", ctx.arrival_flag);
        }
    }

    if (rule) {
        plan.emotion_input.intent.active         = true;
        plan.emotion_input.intent.tag            = rule->tag;
        plan.emotion_input.intent.emotion        = rule->target_emotion;
        plan.emotion_input.intent.intensity      = rule->target_intensity;
        plan.emotion_input.intent.valence_target = rule->valence_target;
        plan.emotion_input.intent.arousal_target = rule->arousal_target;
        plan.emotion_input.intent.block_opposite = rule->block_opposite;
    } else {
        // Default ringan: interest (Anticipation/Low) untuk first_time, serenity (Joy/Low) untuk returning
        const bool is_first = (ctx.arrival == ArrivalStatus::FirstTime);
        plan.emotion_input.intent.active    = true;
        plan.emotion_input.intent.tag       = "startup_greeting";
        plan.emotion_input.intent.emotion   = is_first ? PlutchikEmotion::Anticipation : PlutchikEmotion::Joy;
        plan.emotion_input.intent.intensity = EmotionIntensity::Low;
        plutchik_default_va(plan.emotion_input.intent.emotion,
                            plan.emotion_input.intent.intensity,
                            plan.emotion_input.intent.valence_target,
                            plan.emotion_input.intent.arousal_target);
    }

    std::ostringstream sit;
    sit << "[SITUASI STARTUP: waktu=" << ctx.time_label_id
        << " | status=" << arrival_status_label_id(ctx.arrival);
    if (!ctx.warm_topic_label.empty()) {
        sit << " | topik_terakhir=" << ctx.warm_topic_label;
    }
    sit << "]";
    plan.situation_block = sit.str();

    plan.internal_cue_text =
        "Pengguna baru membuka aplikasi. Berikan sapaan pembuka yang singkat (1-2 kalimat), "
        "alami, dan sesuai gaya bicaramu.";
    return plan;
}

std::string GreetingManager::render_turn_greeting_context(const GreetingContext& ctx) {
    std::ostringstream oss;
    oss << "[SITUASI SAPAAN: waktu=" << ctx.time_label_id
        << " | status=" << arrival_status_label_id(ctx.arrival) << "]";
    return oss.str();
}

std::string GreetingManager::render_previous_startup_note(const std::string& startup_greeting_text) {
    if (startup_greeting_text.empty()) return "";
    return "[SAPAAN PEMBUKA KAMU TADI: \"" + startup_greeting_text + "\"]";
}

} // namespace simulacrum::agent
