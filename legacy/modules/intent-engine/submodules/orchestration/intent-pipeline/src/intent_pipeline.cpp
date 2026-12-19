#include "intent-pipeline/intent_pipeline.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

using json = nlohmann::json;

PipelineDefinitions parse_pipeline_definitions(const std::string& json_text) {
    PipelineDefinitions out;
    out.intents = std::make_shared<IntentDefinitionSet>(
        parse_definitions(json_text, {.allow_extension_phases = true}));

    json j = json::parse(json_text);
    if (!j.is_object()) throw std::runtime_error("root harus object");
    if (j.contains("phase_5_actions")) {
        out.actions = parse_actions_phase_json(j["phase_5_actions"].dump(), out.intents.get());
    }
    if (j.contains("phase_6_inject")) {
        out.inject = parse_inject_phase_json(j["phase_6_inject"].dump(), out.intents.get());
    }
    return out;
}

PipelineDefinitions load_pipeline_definitions_from_json(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("tidak bisa membuka file definisi pipeline: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    try {
        return parse_pipeline_definitions(ss.str());
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

IntentPipeline::IntentPipeline(EmbeddingAdapter::Ptr adapter,
                               PipelineDefinitions defs)
    : defs_(std::move(defs)),
      aliases_(std::make_shared<VariableAliasRegistry>()),
      recognizer_(std::move(adapter), defs_.intents) {
    if (!defs_.intents) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
    initialize_wiring();
}

IntentPipeline::IntentPipeline(EmbeddingAdapter::Ptr adapter,
                               std::shared_ptr<const IntentDefinitionSet> intents)
    : defs_{std::move(intents), {}, {}},
      aliases_(std::make_shared<VariableAliasRegistry>()),
      recognizer_(std::move(adapter), defs_.intents) {
    if (!defs_.intents) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
    initialize_wiring();
}

void IntentPipeline::initialize_wiring() {
    injector_.set_aliases(aliases_);
    configure_executor_from_config(executor_, defs_.actions);
    configure_injector_from_config(injector_, defs_.inject);

    auto aliases = aliases_;
    const size_t max_depth = defs_.inject.configured ? defs_.inject.max_alias_depth : size_t{8};
    executor_.set_arg_resolver([aliases, max_depth](const std::string& tpl, const SystemState& state) {
        return aliases->resolve(tpl, state, max_depth);
    });
}

ActivationMap IntentPipeline::build_activation_map(const IntentResult& ir) {
    ActivationMap act;
    for (const auto& match : ir.matches) {
        act[match.key] = IntentActivation{match.accepted, match.score};
    }
    for (const auto& match : ir.state_matches) {
        act[match.key] = IntentActivation{match.accepted, match.score};
    }
    return act;
}

PipelineResult IntentPipeline::process(const IntentQuery& query) {
    PipelineResult res;
    res.user_input = query.text;
    res.intent = recognizer_.process(query);
    const ActivationMap act = build_activation_map(res.intent);

    res.execution = executor_.execute(res.intent.state, act);
    res.state = res.execution.state;

    res.injection = inject_with_config(injector_, defs_.inject, query.text, res.state, act);
    res.final_prompt = res.injection.final_user_message;
    return res;
}

ActionResult IntentPipeline::confirm_action(const std::string& request_id, PipelineResult& res) {
    auto act_res = executor_.confirm(request_id, &res.state);
    res.execution.pending.erase(
        std::remove_if(res.execution.pending.begin(), res.execution.pending.end(),
                       [&](const PendingAction& pending) { return pending.request_id == request_id; }),
        res.execution.pending.end());
    res.execution.state = res.state;
    res.execution.results.push_back(act_res);

    res.injection = inject_with_config(
        injector_, defs_.inject, res.user_input, res.state, build_activation_map(res.intent));
    res.final_prompt = res.injection.final_user_message;
    return act_res;
}

ActionResult IntentPipeline::reject_action(const std::string& request_id,
                                           PipelineResult& res,
                                           const std::string& reason) {
    auto act_res = executor_.reject(request_id, reason);
    res.execution.pending.erase(
        std::remove_if(res.execution.pending.begin(), res.execution.pending.end(),
                       [&](const PendingAction& pending) { return pending.request_id == request_id; }),
        res.execution.pending.end());
    res.execution.results.push_back(act_res);
    if (executor_.config().write_diagnostics_to_state && !act_res.action_name.empty()) {
        res.state.set("exec." + act_res.action_name + ".status", action_status_name(act_res.status));
        res.execution.state = res.state;
    }
    return act_res;
}

} // namespace simulacrum::intent
