#pragma once
#include "action-executor/action_config.hpp"
#include "action-executor/action_executor.hpp"
#include "intent-recognizer/intent_recognizer.hpp"
#include "prompt-injector/inject_config.hpp"
#include "prompt-injector/instruction_injector.hpp"

#include <memory>
#include <string>

namespace simulacrum::intent {

struct PipelineDefinitions {
    std::shared_ptr<const IntentDefinitionSet> intents;
    ActionsPhaseConfig actions;
    InjectPhaseConfig inject;
};

PipelineDefinitions parse_pipeline_definitions(const std::string& json_text);
PipelineDefinitions load_pipeline_definitions_from_json(const std::string& path);

struct PipelineResult {
    std::string user_input;
    IntentResult intent;
    ExecutionBatch execution;
    InjectionResult injection;
    SystemState state;
    std::string final_prompt;

    bool ok() const { return intent.ok(); }
    bool has_pending_actions() const { return execution.has_pending(); }
};

class IntentPipeline {
public:
    IntentPipeline(EmbeddingAdapter::Ptr adapter, PipelineDefinitions defs);
    IntentPipeline(EmbeddingAdapter::Ptr adapter,
                   std::shared_ptr<const IntentDefinitionSet> intents);

    bool build_prototypes(std::string* error_out = nullptr) {
        return recognizer_.build_prototypes(error_out);
    }
    bool save_prototypes(const std::string& path) const {
        return recognizer_.save_prototypes(path);
    }
    bool load_prototypes(const std::string& path) {
        return recognizer_.load_prototypes(path);
    }

    PipelineResult process(const IntentQuery& query);
    ActionResult confirm_action(const std::string& request_id, PipelineResult& result);
    ActionResult reject_action(const std::string& request_id,
                               PipelineResult& result,
                               const std::string& reason = "");

    IntentRecognizer& recognizer() { return recognizer_; }
    ActionExecutor& executor() { return executor_; }
    InstructionInjector& injector() { return injector_; }
    VariableAliasRegistry& aliases() { return *aliases_; }

    const IntentDefinitionSet& definitions() const { return *defs_.intents; }
    const PipelineDefinitions& pipeline_definitions() const { return defs_; }

private:
    PipelineDefinitions defs_;
    VariableAliasRegistry::Ptr aliases_;
    IntentRecognizer recognizer_;
    ActionExecutor executor_;
    InstructionInjector injector_;

    void initialize_wiring();
    static ActivationMap build_activation_map(const IntentResult& ir);
};

} // namespace simulacrum::intent
