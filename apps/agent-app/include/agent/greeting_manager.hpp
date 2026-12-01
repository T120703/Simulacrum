#pragma once

#include "agent/persona_store.hpp"
#include "agent/plutchik_emotion.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::agent {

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
    std::string   warm_topic_label;
};

struct StartupGreetingPlan {
    GreetingContext        context;
    EmotionTransitionInput emotion_input;
    std::string            intent_tag = "startup_greeting";
    std::string            situation_block;   // Disisipkan ke Posisi 3
    std::string            internal_cue_text; // Input pemicu internal ke LLM untuk sapaan pembuka
};

// Pengelola Greeting (Startup Greeting mode LLM + Turn Greeting konteks situasional).
class GreetingManager {
public:
    explicit GreetingManager(int64_t idle_gap_sec = 1800);

    void set_idle_gap_sec(int64_t sec) { idle_gap_sec_ = sec; }

    // Hitung konteks lokal saat ini (override_hour >= 0 dipakai untuk unit test deterministik)
    GreetingContext build_context(size_t total_past_turns,
                                  int64_t last_turn_at_ms,
                                  int64_t now_ms,
                                  const std::string& warm_topic_label = "",
                                  int override_hour = -1) const;

    // Rencana lengkap untuk 1x panggilan LLM Startup Greeting saat TUI dibuka
    StartupGreetingPlan build_startup_plan(const PersonaStore* store,
                                           const GreetingContext& ctx,
                                           int64_t now_ms) const;

    // Blok singkat [SITUASI] di Posisi 3 ketika user menyapa di tengah/awal chat
    static std::string render_turn_greeting_context(const GreetingContext& ctx);

    // 1 baris catatan ephemeral di Posisi 3 pada turn #1 agar LLM ingat sapaan pembukanya
    // tanpa menyisipkan pesan assistant yatim di awal Posisi 2 Working Memory.
    static std::string render_previous_startup_note(const std::string& startup_greeting_text);

    static int current_local_hour();

private:
    int64_t idle_gap_sec_ = 1800;
};

} // namespace simulacrum::agent
