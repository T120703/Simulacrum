#pragma once
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include "consilium/intentio/emitter/intention_emitter.hpp"
#include <memory>
#include <string>
namespace simulacrum::consilium::intentio {
using PipelineDefinitions=IntentDefinitionSet;
PipelineDefinitions parse_pipeline_definitions(const std::string&);
struct PipelineResult { IntentResult intent; EmissionBatch emission; bool ok() const {return intent.ok()&&emission.errors.empty();} bool has_intentions() const {return !emission.empty();} };
class IntentPipeline {
public:
 explicit IntentPipeline(PipelineDefinitions,EmbeddingAdapter::Ptr adapter=nullptr);
 IntentPipeline(PipelineDefinitions,std::shared_ptr<IIntentRetriever>);
 void set_enabled(bool value){recognizer_.set_enabled(value);emitter_.set_enabled(value);}
 const IntentioConfig& config() const {return defs_->config;}
 PipelineResult process(const IntentQuery&) const;
 IntentRecognizer& recognizer(){return recognizer_;}
 const IntentRecognizer& recognizer() const {return recognizer_;}
 IntentionEmitter& emitter(){return emitter_;}
 const IntentionEmitter& emitter() const {return emitter_;}
private:
 std::shared_ptr<const PipelineDefinitions> defs_;
 std::shared_ptr<IIntentRetriever> retriever_;
 IntentRecognizer recognizer_;
 IntentionEmitter emitter_;
};
}
