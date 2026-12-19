#pragma once
#ifndef CONSILIUM_INTENTIO_HAS_RECOGNIZER
#define CONSILIUM_INTENTIO_HAS_RECOGNIZER 1
#endif
#ifndef CONSILIUM_INTENTIO_HAS_EMITTER
#define CONSILIUM_INTENTIO_HAS_EMITTER 1
#endif
#ifndef CONSILIUM_INTENTIO_HAS_PIPELINE
#define CONSILIUM_INTENTIO_HAS_PIPELINE 1
#endif
#include "consilium/intentio/types/intent_types.hpp"
#include "consilium/intentio/types/intent_definition.hpp"
#if CONSILIUM_INTENTIO_HAS_RECOGNIZER
#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include "consilium/intentio/recognizer/text_preprocessor.hpp"
#include "consilium/intentio/recognizer/intent_classifier.hpp"
#include "consilium/intentio/recognizer/state_enricher.hpp"
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#endif
#if CONSILIUM_INTENTIO_HAS_EMITTER
#include "consilium/intentio/emitter/variable_alias.hpp"
#include "consilium/intentio/emitter/intention_emitter.hpp"
#include "consilium/intentio/emitter/emit_config.hpp"
#endif
#if CONSILIUM_INTENTIO_HAS_PIPELINE
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#endif
