#include "action-executor/action_config.hpp"

#include <nlohmann/json.hpp>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

using json = nlohmann::json;

namespace {

std::string value_to_string(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number() || v.is_boolean()) return v.dump();
    throw std::runtime_error("nilai harus string, number, atau boolean");
}

std::map<std::string, std::string> parse_string_map(const json& obj, const std::string& ctx) {
    if (!obj.is_object()) throw std::runtime_error(ctx + " harus object");
    std::map<std::string, std::string> out;
    for (auto it = obj.begin(); it != obj.end(); ++it) out[it.key()] = value_to_string(it.value());
    return out;
}

ExecutionPolicy parse_policy(const std::string& s, bool allow_inherit, const std::string& ctx) {
    if (s == "auto") return ExecutionPolicy::Auto;
    if (s == "confirm" || s == "require_confirmation") return ExecutionPolicy::RequireConfirmation;
    if (s == "deny") return ExecutionPolicy::Deny;
    if (allow_inherit && s == "inherit") return ExecutionPolicy::Inherit;
    throw std::runtime_error(ctx + ": policy tidak valid '" + s + "'");
}

ActionsPhaseConfig parse_phase5_object(const json& p5,
                                       const IntentDefinitionSet* defs) {
    if (!p5.is_object()) throw std::runtime_error("phase_5_actions harus object");

    ActionsPhaseConfig cfg;
    cfg.configured = true;
    cfg.enabled = p5.value("enabled", true);
    cfg.allow_external_programs = p5.value("allow_external_programs", false);
    cfg.default_timeout_ms = p5.value("default_timeout_ms", 5000);
    cfg.max_output_bytes = p5.value("max_output_bytes", size_t{65536});
    cfg.max_actions_per_run = p5.value("max_actions_per_run", 8);
    cfg.write_diagnostics_to_state = p5.value("write_diagnostics_to_state", true);
    cfg.expand_args_with_aliases = p5.value("expand_args_with_aliases", true);

    if (p5.contains("default_function_policy")) {
        cfg.default_function_policy = parse_policy(p5["default_function_policy"].get<std::string>(), false,
                                                   "phase_5_actions.default_function_policy");
    }
    if (p5.contains("default_program_policy")) {
        cfg.default_program_policy = parse_policy(p5["default_program_policy"].get<std::string>(), false,
                                                 "phase_5_actions.default_program_policy");
    }
    if (cfg.default_timeout_ms < 0 || cfg.max_actions_per_run < 0) {
        throw std::runtime_error("phase_5_actions: default_timeout_ms/max_actions_per_run harus >= 0");
    }

    if (p5.contains("allowed_programs")) {
        if (!p5["allowed_programs"].is_array()) {
            throw std::runtime_error("phase_5_actions.allowed_programs harus array");
        }
        for (const auto& item : p5["allowed_programs"]) {
            if (!item.is_string() || item.get<std::string>().empty()) {
                throw std::runtime_error("phase_5_actions.allowed_programs harus string non-empty");
            }
            cfg.allowed_programs.push_back(item.get<std::string>());
        }
    }

    if (p5.contains("actions")) {
        if (!p5["actions"].is_array()) throw std::runtime_error("phase_5_actions.actions harus array");
        std::set<std::string> seen;
        for (const auto& ja : p5["actions"]) {
            if (!ja.is_object()) throw std::runtime_error("item phase_5_actions.actions harus object");
            ActionSpec a;
            a.name = ja.value("name", "");
            if (a.name.empty()) throw std::runtime_error("phase_5_actions: action tanpa 'name'");
            if (!seen.insert(a.name).second) throw std::runtime_error("phase_5_actions: nama action duplikat '" + a.name + "'");

            const std::string kind = ja.value("kind", "function");
            if (kind == "function") a.kind = ActionKind::Function;
            else if (kind == "program") a.kind = ActionKind::Program;
            else throw std::runtime_error("action '" + a.name + "': kind harus 'function' atau 'program'");

            a.target = ja.value("target", "");
            if (a.target.empty()) throw std::runtime_error("action '" + a.name + "': 'target' wajib non-empty");

            if (ja.contains("args")) {
                if (!ja["args"].is_array()) throw std::runtime_error("action '" + a.name + "': args harus array");
                for (const auto& arg : ja["args"]) a.args.push_back(value_to_string(arg));
            }
            if (ja.contains("named_args")) {
                a.named_args = parse_string_map(ja["named_args"], "action." + a.name + ".named_args");
            }
            a.working_dir = ja.value("working_dir", "");
            a.timeout_ms = ja.value("timeout_ms", 0);
            a.priority = ja.value("priority", 0);
            a.output_state_key = ja.value("output_state_key", "");
            a.trim_output = ja.value("trim_output", true);
            a.description = ja.value("description", "");
            if (a.timeout_ms < 0) throw std::runtime_error("action '" + a.name + "': timeout_ms harus >= 0");
            if (ja.contains("policy")) {
                a.policy = parse_policy(ja["policy"].get<std::string>(), true, "action '" + a.name + "'");
            }
            if (ja.contains("conditions")) {
                json trig = json::object();
                trig["conditions"] = ja["conditions"];
                if (ja.contains("match")) trig["match"] = ja["match"];
                a.trigger = parse_state_trigger_json(trig.dump(), defs, "action '" + a.name + "'");
            }
            cfg.actions.push_back(std::move(a));
        }
    }
    return cfg;
}

} // namespace

ActionsPhaseConfig parse_actions_phase_json(const std::string& text,
                                            const IntentDefinitionSet* defs) {
    return parse_phase5_object(json::parse(text), defs);
}

ActionsPhaseConfig parse_actions_config_from_document(const std::string& text,
                                                      const IntentDefinitionSet* defs) {
    json j = json::parse(text);
    if (!j.is_object()) throw std::runtime_error("root JSON actions config harus object");
    if (j.contains("phase_5_actions")) return parse_phase5_object(j["phase_5_actions"], defs);
    if (j.contains("version") || j.contains("phase_0_preprocess") || j.contains("phase_1_classify") ||
        j.contains("phase_2_modulate") || j.contains("phase_3_triggers") || j.contains("phase_4_enrich") ||
        j.contains("phase_6_inject")) {
        return ActionsPhaseConfig{};
    }
    return parse_phase5_object(j, defs);
}

ActionsPhaseConfig load_actions_config_from_json(const std::string& path,
                                                 const IntentDefinitionSet* defs) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("tidak bisa membuka file actions config: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    try { return parse_actions_config_from_document(ss.str(), defs); }
    catch (const std::exception& e) { throw std::runtime_error(path + ": " + e.what()); }
}

void configure_executor_from_config(ActionExecutor& executor,
                                    const ActionsPhaseConfig& cfg) {
    if (!cfg.configured) return;

    ExecutorConfig ecfg;
    ecfg.enabled = cfg.enabled;
    ecfg.default_function_policy = cfg.default_function_policy;
    ecfg.default_program_policy = cfg.default_program_policy;
    ecfg.allow_external_programs = cfg.allow_external_programs;
    ecfg.allowed_programs = cfg.allowed_programs;
    ecfg.default_timeout_ms = cfg.default_timeout_ms;
    ecfg.max_output_bytes = cfg.max_output_bytes;
    ecfg.max_actions_per_run = cfg.max_actions_per_run;
    ecfg.write_diagnostics_to_state = cfg.write_diagnostics_to_state;
    ecfg.expand_args_with_aliases = cfg.expand_args_with_aliases;
    executor.set_config(ecfg);

    for (const auto& spec : cfg.actions) {
        ActionDefinition def;
        def.name = spec.name;
        def.kind = spec.kind;
        def.target = spec.target;
        def.args = spec.args;
        def.named_args = spec.named_args;
        def.working_dir = spec.working_dir;
        def.policy = spec.policy;
        def.timeout_ms = spec.timeout_ms;
        def.priority = spec.priority;
        def.output_state_key = spec.output_state_key;
        def.trim_output = spec.trim_output;
        def.description = spec.description;
        def.trigger = spec.trigger;
        executor.register_action(std::move(def));
    }
}

} // namespace simulacrum::intent
