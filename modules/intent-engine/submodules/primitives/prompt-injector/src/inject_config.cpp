#include "prompt-injector/inject_config.hpp"

#include <nlohmann/json.hpp>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

using json = nlohmann::json;

namespace {

bool is_valid_alias_name(const std::string& s) {
    if (s.empty() || s.rfind("state.", 0) == 0) return false;
    for (unsigned char c : s) {
        if (!std::isalnum(c) && c != '_' && c != '.' && c != '-') return false;
    }
    return true;
}

std::string value_to_string(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number() || v.is_boolean()) return v.dump();
    throw std::runtime_error("nilai harus string, number, atau boolean");
}

std::string json_text_or_lines(const json& v, const std::string& ctx) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_array()) {
        std::ostringstream oss;
        for (size_t i = 0; i < v.size(); ++i) {
            if (!v[i].is_string()) {
                throw std::runtime_error(ctx + ": elemen array teks harus string");
            }
            if (i > 0) oss << '\n';
            oss << v[i].get<std::string>();
        }
        return oss.str();
    }
    throw std::runtime_error(ctx + ": harus string atau array of string");
}

InjectionPosition parse_position_enum(const std::string& pos) {
    if (pos == "suffix")  return InjectionPosition::Suffix;
    if (pos == "wrap")    return InjectionPosition::Wrap;
    if (pos == "replace") return InjectionPosition::Replace;
    if (pos == "custom")  return InjectionPosition::Custom;
    return InjectionPosition::Prefix;
}

InjectPhaseConfig parse_phase6_object(const json& p6,
                                      const IntentDefinitionSet* defs_for_ref_check) {
    if (!p6.is_object()) throw std::runtime_error("phase_6_inject harus object");

    InjectPhaseConfig cfg;
    cfg.configured            = true;
    cfg.enabled               = p6.value("enabled", true);
    cfg.position              = p6.value("position", "prefix");
    cfg.max_instruction_chars = p6.value("max_instruction_chars", size_t{0});
    cfg.max_active_rules      = p6.value("max_active_rules", 4);
    cfg.separator             = p6.value("separator", "\n");
    cfg.custom_template       = p6.value("custom_template", "");
    cfg.default_open_tag      = p6.value("default_open_tag", "[INSTRUKSI]");
    cfg.default_close_tag     = p6.value("default_close_tag", "");
    cfg.expand_aliases        = p6.value("expand_aliases", true);
    cfg.max_alias_depth       = p6.value("max_alias_depth", size_t{8});

    if (cfg.position != "prefix" && cfg.position != "suffix" && cfg.position != "wrap" &&
        cfg.position != "replace" && cfg.position != "custom") {
        throw std::runtime_error("phase_6_inject.position tidak valid: '" + cfg.position + "'");
    }
    if (cfg.max_active_rules < 1) {
        throw std::runtime_error("phase_6_inject.max_active_rules harus >= 1");
    }

    if (p6.contains("aliases")) {
        if (!p6["aliases"].is_object()) throw std::runtime_error("phase_6_inject.aliases harus object");
        for (auto it = p6["aliases"].begin(); it != p6["aliases"].end(); ++it) {
            const std::string& name = it.key();
            if (!is_valid_alias_name(name)) {
                throw std::runtime_error("phase_6_inject.aliases: nama alias tidak valid '" + name + "'");
            }
            const json& val = it.value();
            AliasDefinition def;
            def.name = name;
            if (val.is_string() || val.is_array()) {
                def.kind          = AliasKind::Static;
                def.value         = json_text_or_lines(val, "alias '" + name + "'");
                def.expand_nested = true;
            } else if (val.is_object()) {
                def.description = val.value("description", "");
                if (val.contains("state_key")) {
                    if (!val["state_key"].is_string() || val["state_key"].get<std::string>().empty()) {
                        throw std::runtime_error("alias '" + name + "': state_key harus string non-empty");
                    }
                    def.kind  = AliasKind::State;
                    def.value = val["state_key"].get<std::string>();
                    if (val.contains("default")) def.default_value = value_to_string(val["default"]);
                    def.expand_nested = false;
                } else if (val.contains("value")) {
                    def.kind          = AliasKind::Static;
                    def.value         = json_text_or_lines(val["value"], "alias '" + name + "'.value");
                    def.expand_nested = val.value("expand", true);
                    if (val.contains("default")) def.default_value = value_to_string(val["default"]);
                } else {
                    throw std::runtime_error("alias '" + name + "' wajib punya 'value' atau 'state_key'");
                }
            } else {
                throw std::runtime_error("alias '" + name + "' harus string, array, atau object");
            }
            cfg.aliases.push_back(std::move(def));
        }
    }

    if (p6.contains("rules")) {
        if (!p6["rules"].is_array()) throw std::runtime_error("phase_6_inject.rules harus array");
        std::set<std::string> seen;
        for (const auto& jr : p6["rules"]) {
            if (!jr.is_object()) throw std::runtime_error("item phase_6_inject.rules harus object");
            InjectionRuleSpec r;
            r.name = jr.value("name", "");
            if (r.name.empty()) throw std::runtime_error("phase_6_inject.rules: rule tanpa 'name'");
            if (!seen.insert(r.name).second) {
                throw std::runtime_error("phase_6_inject.rules: nama rule duplikat '" + r.name + "'");
            }
            if (!jr.contains("template")) {
                throw std::runtime_error("inject rule '" + r.name + "': field 'template' wajib ada");
            }
            r.template_text = json_text_or_lines(jr["template"], "inject rule '" + r.name + "'.template");
            r.priority      = jr.value("priority", 0);
            r.group         = jr.value("group", "prefix");
            if (r.group != "prefix" && r.group != "suffix") {
                throw std::runtime_error("inject rule '" + r.name + "': group harus 'prefix' atau 'suffix'");
            }
            r.open_tag  = jr.value("open_tag", "");
            r.close_tag = jr.value("close_tag", "");
            if (jr.contains("conditions")) {
                json trig_obj = json::object();
                trig_obj["conditions"] = jr["conditions"];
                if (jr.contains("match")) trig_obj["match"] = jr["match"];
                r.trigger = parse_state_trigger_json(
                    trig_obj.dump(), defs_for_ref_check, "inject rule '" + r.name + "'");
            }
            cfg.rules.push_back(std::move(r));
        }
    }
    return cfg;
}

} // namespace

InjectPhaseConfig parse_inject_phase_json(const std::string& phase6_json_text,
                                          const IntentDefinitionSet* defs_for_ref_check) {
    return parse_phase6_object(json::parse(phase6_json_text), defs_for_ref_check);
}

InjectPhaseConfig parse_inject_config_from_document(const std::string& json_text,
                                                    const IntentDefinitionSet* defs_for_ref_check) {
    json j = json::parse(json_text);
    if (!j.is_object()) throw std::runtime_error("root JSON inject config harus object");

    if (j.contains("phase_6_inject")) {
        return parse_phase6_object(j["phase_6_inject"], defs_for_ref_check);
    }
    if (j.contains("version") || j.contains("phase_0_preprocess") || j.contains("phase_1_classify") ||
        j.contains("phase_2_modulate") || j.contains("phase_3_triggers") || j.contains("phase_4_enrich") ||
        j.contains("phase_5_actions")) {
        return InjectPhaseConfig{};
    }
    return parse_phase6_object(j, defs_for_ref_check);
}

InjectPhaseConfig load_inject_config_from_json(const std::string& path,
                                               const IntentDefinitionSet* defs_for_ref_check) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("tidak bisa membuka file inject config: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    try {
        return parse_inject_config_from_document(ss.str(), defs_for_ref_check);
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

void configure_injector_from_config(InstructionInjector& injector,
                                    const InjectPhaseConfig& cfg) {
    if (!cfg.configured) return;

    InjectionConfig icfg;
    icfg.enabled               = cfg.enabled;
    icfg.position              = parse_position_enum(cfg.position);
    icfg.max_instruction_chars = cfg.max_instruction_chars;
    icfg.max_active_rules      = cfg.max_active_rules;
    icfg.separator             = cfg.separator;
    icfg.custom_template       = cfg.custom_template;
    icfg.default_open_tag      = cfg.default_open_tag;
    icfg.default_close_tag     = cfg.default_close_tag;
    icfg.expand_aliases        = cfg.expand_aliases;
    icfg.max_alias_depth       = cfg.max_alias_depth;
    injector.set_config(icfg);

    for (const auto& alias : cfg.aliases) {
        injector.aliases().register_definition(alias);
    }

    for (const auto& spec : cfg.rules) {
        const std::string gate_key = "__intent_rule." + spec.name;
        const StateTrigger trig = spec.trigger;
        injector.register_template_rule(
            spec.name,
            [gate_key, trig](const SystemState& state) {
                if (state.has(gate_key)) return state.get_bool(gate_key);
                if (trig.empty()) return true;
                ActivationMap fallback_act;
                for (const auto& condition : trig.conditions) {
                    if (condition.source == ConditionSource::Intent) {
                        const bool active = state.get_bool("intent.has." + condition.key, false);
                        fallback_act[condition.key] = IntentActivation{active, active ? 1.0f : 0.0f};
                    }
                }
                return evaluate_trigger(trig, state, fallback_act);
            },
            spec.template_text,
            spec.priority,
            spec.group,
            spec.open_tag,
            spec.close_tag);
    }
}

InjectionResult inject_with_config(const InstructionInjector& injector,
                                   const InjectPhaseConfig& cfg,
                                   const std::string& user_input,
                                   const SystemState& state,
                                   const ActivationMap& activations) {
    if (!cfg.configured || cfg.rules.empty()) {
        return injector.inject_detailed(user_input, state);
    }
    SystemState eval_state = state;
    for (const auto& spec : cfg.rules) {
        const bool fires = spec.trigger.empty() || evaluate_trigger(spec.trigger, state, activations);
        eval_state.set("__intent_rule." + spec.name, fires);
    }
    return injector.inject_detailed(user_input, eval_state);
}

InjectionResult inject_with_intent(const InstructionInjector& injector,
                                   const InjectPhaseConfig& cfg,
                                   const std::string& user_input,
                                   const IntentResult& intent_result,
                                   const SystemState* state_override) {
    ActivationMap activations;
    for (const auto& match : intent_result.matches) {
        activations[match.key] = IntentActivation{match.accepted, match.score};
    }
    for (const auto& match : intent_result.state_matches) {
        activations[match.key] = IntentActivation{match.accepted, match.score};
    }
    const SystemState& state = state_override ? *state_override : intent_result.state;
    return inject_with_config(injector, cfg, user_input, state, activations);
}

} // namespace simulacrum::intent
