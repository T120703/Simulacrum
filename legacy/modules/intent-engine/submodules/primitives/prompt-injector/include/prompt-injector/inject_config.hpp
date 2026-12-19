#pragma once
#include "intent-recognizer/intent_definition.hpp"
#include "intent-recognizer/intent_types.hpp"
#include "prompt-injector/instruction_injector.hpp"
#include "prompt-injector/variable_alias.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace simulacrum::intent {

struct InjectionRuleSpec {
    std::string  name;
    std::string  template_text;
    int          priority = 0;
    std::string  group = "prefix";
    std::string  open_tag;
    std::string  close_tag;
    StateTrigger trigger;
};

struct InjectPhaseConfig {
    bool                         configured            = false;
    bool                         enabled               = true;
    std::string                  position              = "prefix";
    size_t                       max_instruction_chars = 0;
    int                          max_active_rules      = 4;
    std::string                  separator             = "\n";
    std::string                  custom_template;
    std::string                  default_open_tag      = "[INSTRUKSI]";
    std::string                  default_close_tag;
    bool                         expand_aliases        = true;
    size_t                       max_alias_depth       = 8;
    std::vector<AliasDefinition> aliases;
    std::vector<InjectionRuleSpec> rules;
};

InjectPhaseConfig parse_inject_phase_json(const std::string& phase6_json_text,
                                          const IntentDefinitionSet* defs_for_ref_check = nullptr);
InjectPhaseConfig parse_inject_config_from_document(const std::string& json_text,
                                                    const IntentDefinitionSet* defs_for_ref_check = nullptr);
InjectPhaseConfig load_inject_config_from_json(const std::string& path,
                                               const IntentDefinitionSet* defs_for_ref_check = nullptr);

void configure_injector_from_config(InstructionInjector& injector,
                                    const InjectPhaseConfig& cfg);

InjectionResult inject_with_config(const InstructionInjector& injector,
                                   const InjectPhaseConfig& cfg,
                                   const std::string& user_input,
                                   const SystemState& state,
                                   const ActivationMap& activations = {});

InjectionResult inject_with_intent(const InstructionInjector& injector,
                                   const InjectPhaseConfig& cfg,
                                   const std::string& user_input,
                                   const IntentResult& intent_result,
                                   const SystemState* state_override = nullptr);

} // namespace simulacrum::intent
