#pragma once

#include "tts-expressive/tts_types.hpp"

#include <string>
#include <vector>

namespace simulacrum::tts {

class ProsodyPlanner {
public:
    static ExpressionStyle map_emotion_to_style(const std::string& emotion_tag,
                                                const std::string& intensity,
                                                ExpressionStyle fallback);

    static std::vector<ClausePlan> plan(const SpeakRequest& req, int32_t default_speaker_id);

    static std::string normalize_for_cache(const std::string& text);
};

} // namespace simulacrum::tts
