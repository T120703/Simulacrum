#pragma once

#include "persona/emotion_model.hpp"
#include "persona/persona_store.hpp"

#include <cstdint>
#include <string>

namespace simulacrum::persona {

enum class ArrivalStatus : uint8_t {
    FirstTime,
    ReturningSoon,
    ReturningAfterGap
};

const char* arrival_status_flag(ArrivalStatus s);
const char* arrival_status_label_id(ArrivalStatus s);

struct GreetingContext {
    int           local_hour       = 12;
    std::string   time_flag        = "afternoon"; // "morning" | "afternoon" | "evening" | "night"
    std::string   time_label_id    = "siang";     // "pagi" | "siang" | "sore" | "malam"
    ArrivalStatus arrival          = ArrivalStatus::FirstTime;
    std::string   arrival_flag     = "first_time";
    std::string   topic_label;
};

struct StartupGreetingPlan {
    GreetingContext  context;
    EmotionStepInput emotion_input;
    std::string      intent_tag = "startup_greeting";
    std::string      situation_block;
    std::string      internal_cue_text;
};

class GreetingManager {
public:
    explicit GreetingManager(int64_t idle_gap_sec = 1800);

    void set_idle_gap_sec(int64_t sec) { idle_gap_sec_ = sec; }

    GreetingContext build_context(size_t total_past_turns,
                                  int64_t last_turn_at_ms,
                                  int64_t now_ms,
                                  const std::string& topic_label = "",
                                  int override_hour = -1) const;

    StartupGreetingPlan build_startup_plan(const PersonaStore* store,
                                           const GreetingContext& ctx,
                                           int64_t now_ms) const;

    static std::string render_turn_greeting_context(const GreetingContext& ctx);
    static std::string render_previous_startup_note(const std::string& startup_greeting_text);
    static int         current_local_hour();

private:
    int64_t idle_gap_sec_ = 1800;
};

} // namespace simulacrum::persona