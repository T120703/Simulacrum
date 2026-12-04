#pragma once

#ifndef INTENT_ENGINE_HAS_RECOGNIZER
#  define INTENT_ENGINE_HAS_RECOGNIZER 1
#endif

#ifndef INTENT_ENGINE_HAS_PROMPT_INJECTOR
#  define INTENT_ENGINE_HAS_PROMPT_INJECTOR 1
#endif

#ifndef INTENT_ENGINE_HAS_ACTION_EXECUTOR
#  define INTENT_ENGINE_HAS_ACTION_EXECUTOR 1
#endif

#ifndef INTENT_ENGINE_HAS_PIPELINE
#  define INTENT_ENGINE_HAS_PIPELINE 1
#endif

#if INTENT_ENGINE_HAS_RECOGNIZER
#  include "intent-recognizer/intent_types.hpp"
#  include "intent-recognizer/embedding_adapter.hpp"
#  include "intent-recognizer/runtime_embedding_adapter.hpp"
#  include "intent-recognizer/text_preprocessor.hpp"
#  include "intent-recognizer/intent_definition.hpp"
#  include "intent-recognizer/intent_classifier.hpp"
#  include "intent-recognizer/state_enricher.hpp"
#  include "intent-recognizer/intent_recognizer.hpp"
#endif

#if INTENT_ENGINE_HAS_PROMPT_INJECTOR
#  include "prompt-injector/variable_alias.hpp"
#  include "prompt-injector/instruction_injector.hpp"
#  include "prompt-injector/inject_config.hpp"
#endif

#if INTENT_ENGINE_HAS_ACTION_EXECUTOR
#  include "action-executor/action_executor.hpp"
#  include "action-executor/action_config.hpp"
#endif

#if INTENT_ENGINE_HAS_PIPELINE
#  include "intent-pipeline/intent_pipeline.hpp"
#endif

namespace simulacrum::intent_engine {
    using namespace simulacrum::intent;
}
