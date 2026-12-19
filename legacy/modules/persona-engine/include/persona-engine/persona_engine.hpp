#pragma once

#ifndef PERSONA_ENGINE_HAS_EMOTION_MODEL
#  define PERSONA_ENGINE_HAS_EMOTION_MODEL 1
#endif

#ifndef PERSONA_ENGINE_HAS_PERSONA
#  if defined(__has_include)
#    if __has_include("persona/persona_engine.hpp")
#      define PERSONA_ENGINE_HAS_PERSONA 1
#    else
#      define PERSONA_ENGINE_HAS_PERSONA 0
#    endif
#  else
#    define PERSONA_ENGINE_HAS_PERSONA 0
#  endif
#endif

#if PERSONA_ENGINE_HAS_EMOTION_MODEL
#  include "emotion-model/emotion_model.hpp"
#endif

#if PERSONA_ENGINE_HAS_PERSONA
#  include "persona/persona_types.hpp"
#  include "persona/embedding_adapter.hpp"
#  include "persona/emotion_model.hpp"
#  include "persona/persona_store.hpp"
#  include "persona/persona_trigger_matcher.hpp"
#  include "persona/external_feedback_analyzer.hpp"
#  include "persona/greeting_manager.hpp"
#  include "persona/persona_prompt_formatter.hpp"
#  include "persona/persona_engine.hpp"
#endif

namespace simulacrum::persona_engine {
#if PERSONA_ENGINE_HAS_PERSONA
    using namespace simulacrum::persona;
#elif PERSONA_ENGINE_HAS_EMOTION_MODEL
    using namespace simulacrum::emotion;
#endif
} // namespace simulacrum::persona_engine
