#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace simulacrum::cognitive {

using DifficultyLogSink = std::function<void(const std::string&, const std::string&, const std::string&)>;

enum class DifficultyClass : uint8_t { Easy = 0, Medium, Hard };

inline const char* difficulty_class_name(DifficultyClass value) {
    switch (value) {
        case DifficultyClass::Easy: return "easy";
        case DifficultyClass::Medium: return "medium";
        case DifficultyClass::Hard: return "hard";
    }
    return "medium";
}

inline bool parse_difficulty_class(const std::string& text, DifficultyClass& out) {
    if (text == "easy") { out = DifficultyClass::Easy; return true; }
    if (text == "medium") { out = DifficultyClass::Medium; return true; }
    if (text == "hard") { out = DifficultyClass::Hard; return true; }
    return false;
}

inline DifficultyClass classify_ease(float ease, int branch_count) {
    if (branch_count > 0 || ease <= 0.35f) return DifficultyClass::Hard;
    if (ease >= 0.65f) return DifficultyClass::Easy;
    return DifficultyClass::Medium;
}

struct TaskExperience {
    int64_t exp_id = 0;
    std::string goal_title;
    std::string topic_id;
    int steps_taken = 0;
    int branch_count = 0;
    bool succeeded = true;
    int64_t duration_ms = 0;
    std::string summary;
    int64_t created_at_ms = 0;
};

} // namespace simulacrum::cognitive
