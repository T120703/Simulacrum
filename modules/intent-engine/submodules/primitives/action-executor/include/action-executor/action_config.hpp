#pragma once
#include "action-executor/action_executor.hpp"
#include "intent-recognizer/intent_definition.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace simulacrum::intent {

struct ActionSpec {
    std::string name;
    ActionKind kind = ActionKind::Function;
    std::string target;
    std::vector<std::string> args;
    std::map<std::string, std::string> named_args;
    std::string working_dir;
    ExecutionPolicy policy = ExecutionPolicy::Inherit;
    int timeout_ms = 0;
    int priority = 0;
    std::string output_state_key;
    bool trim_output = true;
    std::string description;
    StateTrigger trigger;
};

struct ActionsPhaseConfig {
    bool configured = false;
    bool enabled = true;
    ExecutionPolicy default_function_policy = ExecutionPolicy::Auto;
    ExecutionPolicy default_program_policy = ExecutionPolicy::RequireConfirmation;
    bool allow_external_programs = false;
    std::vector<std::string> allowed_programs;
    int default_timeout_ms = 5000;
    size_t max_output_bytes = 65536;
    int max_actions_per_run = 8;
    bool write_diagnostics_to_state = true;
    bool expand_args_with_aliases = true;
    std::vector<ActionSpec> actions;
};

ActionsPhaseConfig parse_actions_phase_json(const std::string&,
    const IntentDefinitionSet* defs_for_ref_check = nullptr);
ActionsPhaseConfig parse_actions_config_from_document(const std::string&,
    const IntentDefinitionSet* defs_for_ref_check = nullptr);
ActionsPhaseConfig load_actions_config_from_json(const std::string&,
    const IntentDefinitionSet* defs_for_ref_check = nullptr);
void configure_executor_from_config(ActionExecutor&, const ActionsPhaseConfig&);

} // namespace simulacrum::intent
