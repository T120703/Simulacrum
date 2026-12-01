#include "intent-injector/intent_pipeline.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

namespace {

InjectionPosition parse_position_enum(const std::string& pos) {
    if (pos == "suffix")  return InjectionPosition::Suffix;
    if (pos == "wrap")    return InjectionPosition::Wrap;
    if (pos == "replace") return InjectionPosition::Replace;
    if (pos == "custom")  return InjectionPosition::Custom;
    return InjectionPosition::Prefix;
}

} // namespace

void configure_executor_from_definitions(ActionExecutor& executor,
                                         const IntentDefinitionSet& defs) {
    if (!defs.actions.configured) return;

    ExecutorConfig cfg;
    cfg.enabled                    = defs.actions.enabled;
    cfg.default_function_policy    = defs.actions.default_function_policy;
    cfg.default_program_policy     = defs.actions.default_program_policy;
    cfg.allow_external_programs    = defs.actions.allow_external_programs;
    cfg.allowed_programs           = defs.actions.allowed_programs;
    cfg.default_timeout_ms         = defs.actions.default_timeout_ms;
    cfg.max_output_bytes           = defs.actions.max_output_bytes;
    cfg.max_actions_per_run        = defs.actions.max_actions_per_run;
    cfg.write_diagnostics_to_state = defs.actions.write_diagnostics_to_state;
    cfg.expand_args_with_aliases   = defs.actions.expand_args_with_aliases;
    executor.set_config(cfg);

    for (const auto& spec : defs.actions.actions) {
        ActionDefinition def;
        def.name             = spec.name;
        def.kind             = spec.kind;
        def.target           = spec.target;
        def.args             = spec.args;
        def.named_args       = spec.named_args;
        def.working_dir      = spec.working_dir;
        def.policy           = spec.policy;
        def.timeout_ms       = spec.timeout_ms;
        def.priority         = spec.priority;
        def.output_state_key = spec.output_state_key;
        def.trim_output      = spec.trim_output;
        def.description      = spec.description;
        def.trigger          = spec.trigger;
        executor.register_action(std::move(def));
    }
}

void configure_injector_from_definitions(InstructionInjector& injector,
                                         const IntentDefinitionSet& defs) {
    if (!defs.inject.configured) return;

    InjectionConfig cfg;
    cfg.enabled               = defs.inject.enabled;
    cfg.position              = parse_position_enum(defs.inject.position);
    cfg.max_instruction_chars = defs.inject.max_instruction_chars;
    cfg.max_active_rules      = defs.inject.max_active_rules;
    cfg.separator             = defs.inject.separator;
    cfg.custom_template       = defs.inject.custom_template;
    cfg.default_open_tag      = defs.inject.default_open_tag;
    cfg.default_close_tag     = defs.inject.default_close_tag;
    cfg.expand_aliases        = defs.inject.expand_aliases;
    cfg.max_alias_depth       = defs.inject.max_alias_depth;
    injector.set_config(cfg);

    for (const auto& alias : defs.inject.aliases) {
        injector.aliases().register_definition(alias);
    }

    for (const auto& spec : defs.inject.rules) {
        const std::string gate_key = "__intent_rule." + spec.name;
        StateTrigger trig = spec.trigger;
        injector.register_template_rule(
            spec.name,
            [gate_key, trig](const SystemState& s) {
                if (s.has(gate_key)) return s.get_bool(gate_key);
                if (trig.empty()) return true;
                ActivationMap fallback_act;
                for (const auto& c : trig.conditions) {
                    if (c.source == ConditionSource::Intent) {
                        const bool active = s.get_bool("intent.has." + c.key, false);
                        fallback_act[c.key] = IntentActivation{active, active ? 1.0f : 0.0f};
                    }
                }
                return evaluate_trigger(trig, s, fallback_act);
            },
            spec.template_text,
            spec.priority,
            spec.group,
            spec.open_tag,
            spec.close_tag
        );
    }
}

IntentPipeline::IntentPipeline(EmbeddingAdapter::Ptr adapter,
                               std::shared_ptr<const IntentDefinitionSet> defs)
    : defs_(std::move(defs)),
      aliases_(std::make_shared<VariableAliasRegistry>()),
      recognizer_(std::move(adapter), defs_) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
    executor_.set_aliases(aliases_);
    injector_.set_aliases(aliases_);
    configure_executor_from_definitions(executor_, *defs_);
    configure_injector_from_definitions(injector_, *defs_);
}

ActivationMap IntentPipeline::build_activation_map(const IntentResult& ir) {
    ActivationMap act;
    for (const auto& m : ir.matches) {
        act[m.key] = IntentActivation{m.accepted, m.score};
    }
    for (const auto& m : ir.state_matches) {
        act[m.key] = IntentActivation{m.accepted, m.score};
    }
    return act;
}

InjectionResult IntentPipeline::run_injection(const std::string& user_input,
                                              const SystemState& state,
                                              const ActivationMap& act) const {
    if (!defs_->inject.configured || defs_->inject.rules.empty()) {
        return injector_.inject_detailed(user_input, state);
    }
    SystemState eval_state = state;
    for (const auto& spec : defs_->inject.rules) {
        const bool fires = spec.trigger.empty()
                               ? true
                               : evaluate_trigger(spec.trigger, state, act);
        eval_state.set("__intent_rule." + spec.name, fires);
    }
    return injector_.inject_detailed(user_input, eval_state);
}

PipelineResult IntentPipeline::process(const IntentQuery& query) {
    PipelineResult res;
    res.user_input = query.text;

    // [Phase 0..4] Klasifikasi, modulasi, trigger bertahap, enrichment
    res.intent = recognizer_.process(query);
    const ActivationMap act = build_activation_map(res.intent);

    // [Phase 5] Eksekusi fungsi / program sesuai pagar policy
    res.execution = executor_.execute(res.intent.state, act);
    res.state     = res.execution.state;

    // [Phase 6] Injeksi instruksi & alias teks panjang ke prompt LLM
    res.injection    = run_injection(query.text, res.state, act);
    res.final_prompt = res.injection.final_user_message;
    return res;
}

ActionResult IntentPipeline::confirm_action(const std::string& request_id, PipelineResult& res) {
    auto act_res = executor_.confirm(request_id, &res.state);
    res.execution.pending.erase(
        std::remove_if(res.execution.pending.begin(), res.execution.pending.end(),
                       [&](const PendingAction& p) { return p.request_id == request_id; }),
        res.execution.pending.end());
    res.execution.state = res.state;
    res.execution.results.push_back(act_res);

    res.injection    = run_injection(res.user_input, res.state, build_activation_map(res.intent));
    res.final_prompt = res.injection.final_user_message;
    return act_res;
}

ActionResult IntentPipeline::reject_action(const std::string& request_id,
                                           PipelineResult& res,
                                           const std::string& reason) {
    auto act_res = executor_.reject(request_id, reason);
    res.execution.pending.erase(
        std::remove_if(res.execution.pending.begin(), res.execution.pending.end(),
                       [&](const PendingAction& p) { return p.request_id == request_id; }),
        res.execution.pending.end());
    res.execution.results.push_back(act_res);
    if (executor_.config().write_diagnostics_to_state && !act_res.action_name.empty()) {
        res.state.set("exec." + act_res.action_name + ".status", action_status_name(act_res.status));
        res.execution.state = res.state;
    }
    return act_res;
}

} // namespace simulacrum::intent