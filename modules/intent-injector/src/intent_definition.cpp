#include "intent-injector/intent_definition.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace simulacrum::intent {

using json = nlohmann::json;

namespace {

bool as_number(const std::string& s, double& out) {
    if (s.empty()) return false;
    std::istringstream iss(s);
    iss.imbue(std::locale::classic());
    double v = 0.0;
    if (!(iss >> std::noskipws >> v) || !iss.eof() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

StateOp parse_op(const std::string& s) {
    if (s == "exists")     return StateOp::Exists;
    if (s == "not_exists") return StateOp::NotExists;
    if (s == "eq")         return StateOp::Eq;
    if (s == "ne")         return StateOp::Ne;
    if (s == "gt")         return StateOp::Gt;
    if (s == "ge" || s == "gte") return StateOp::Ge;
    if (s == "lt")         return StateOp::Lt;
    if (s == "le" || s == "lte") return StateOp::Le;
    if (s == "contains")   return StateOp::Contains;
    if (s == "active")     return StateOp::Active;
    if (s == "not_active") return StateOp::NotActive;
    throw std::runtime_error("trigger op tidak dikenal: '" + s + "'");
}

std::string value_to_string(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number() || v.is_boolean()) return v.dump();
    throw std::runtime_error("nilai harus string, number, atau boolean");
}

std::map<std::string, std::string> parse_string_map(const json& obj, const std::string& ctx) {
    if (!obj.is_object()) throw std::runtime_error(ctx + " harus object");
    std::map<std::string, std::string> out;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        out[it.key()] = value_to_string(it.value());
    }
    return out;
}

TriggerCondition parse_condition(const json& jc, const std::string& intent_key) {
    TriggerCondition c;
    c.key = jc.value("key", "");
    if (c.key.empty()) throw std::runtime_error(intent_key + ": condition tanpa key");

    const std::string src = jc.value("source", "state");
    if (src == "state")       c.source = ConditionSource::State;
    else if (src == "intent") c.source = ConditionSource::Intent;
    else throw std::runtime_error(intent_key + ": source harus 'state' atau 'intent'");

    if (!jc.contains("op")) throw std::runtime_error(intent_key + ": condition tanpa op");
    c.op = parse_op(jc["op"].get<std::string>());

    if (c.source == ConditionSource::Intent) {
        if (c.op != StateOp::Active && c.op != StateOp::NotActive) {
            throw std::runtime_error(intent_key + ": op intent harus 'active' atau 'not_active'");
        }
        if (jc.contains("min_score")) {
            if (c.op != StateOp::Active) {
                throw std::runtime_error(intent_key + ": min_score hanya valid untuk op 'active'");
            }
            c.min_score = jc["min_score"].get<float>();
            if (!std::isfinite(c.min_score) || c.min_score < -1.0f || c.min_score > 1.0f) {
                throw std::runtime_error(intent_key + ": min_score harus di rentang [-1, 1]");
            }
        }
    } else {
        if (c.op == StateOp::Active || c.op == StateOp::NotActive) {
            throw std::runtime_error(intent_key + ": op active/not_active butuh source='intent'");
        }
        if (c.op != StateOp::Exists && c.op != StateOp::NotExists) {
            if (!jc.contains("value")) {
                throw std::runtime_error(intent_key + ": op '" +
                    jc["op"].get<std::string>() + "' butuh 'value'");
            }
            c.value = value_to_string(jc["value"]);
        }
    }
    return c;
}

PreprocessingConfig parse_preprocessing(const json& jp) {
    if (!jp.is_object()) throw std::runtime_error("preprocessing harus object");
    PreprocessingConfig cfg;
    if (jp.contains("clause_split")) {
        const auto& jc = jp["clause_split"];
        if (!jc.is_object()) throw std::runtime_error("preprocessing.clause_split harus object");
        cfg.clause_split.enabled           = jc.value("enabled", false);
        cfg.clause_split.min_clause_chars  = jc.value("min_clause_chars", size_t{2});
        cfg.clause_split.max_clauses       = jc.value("max_clauses", size_t{6});
        cfg.clause_split.include_full_text = jc.value("include_full_text", true);
        if (jc.contains("delimiters")) {
            cfg.clause_split.delimiters.clear();
            for (const auto& d : jc["delimiters"]) {
                if (!d.is_string() || d.get<std::string>().empty()) {
                    throw std::runtime_error("clause_split.delimiters harus array string non-empty");
                }
                cfg.clause_split.delimiters.push_back(d.get<std::string>());
            }
        }
        if (jc.contains("connectors")) {
            cfg.clause_split.connectors.clear();
            for (const auto& c : jc["connectors"]) {
                if (!c.is_string() || c.get<std::string>().empty()) {
                    throw std::runtime_error("clause_split.connectors harus array string non-empty");
                }
                cfg.clause_split.connectors.push_back(c.get<std::string>());
            }
        }
    }
    if (jp.contains("multi_question")) {
        const auto& jmq = jp["multi_question"];
        if (!jmq.is_object()) throw std::runtime_error("preprocessing.multi_question harus object");
        cfg.multi_question.enabled           = jmq.value("enabled", false);
        cfg.multi_question.evaluate_per_unit = jmq.value("evaluate_per_unit", true);
        auto read_str_list = [&](const char* field, std::vector<std::string>& target) {
            if (!jmq.contains(field)) return;
            if (!jmq[field].is_array()) {
                throw std::runtime_error(std::string("multi_question.") + field + " harus array");
            }
            target.clear();
            for (const auto& item : jmq[field]) {
                if (!item.is_string() || item.get<std::string>().empty()) {
                    throw std::runtime_error(std::string("multi_question.") + field + " harus string non-empty");
                }
                target.push_back(item.get<std::string>());
            }
        };
        read_str_list("question_markers", cfg.multi_question.question_markers);
        read_str_list("split_conjunctions", cfg.multi_question.split_conjunctions);
        read_str_list("strip_leading_conjunctions", cfg.multi_question.strip_leading_conjunctions);
    }
    if (jp.contains("cues")) {
        if (!jp["cues"].is_array()) throw std::runtime_error("preprocessing.cues harus array");
        for (const auto& jq : jp["cues"]) {
            CueRule r;
            r.key = jq.value("key", "");
            if (r.key.empty()) throw std::runtime_error("cue tanpa 'key'");
            if (!jq.contains("value")) throw std::runtime_error("cue '" + r.key + "' tanpa 'value'");
            r.value = value_to_string(jq["value"]);
            r.strip_from_clause = jq.value("strip_from_clause", false);
            if (!jq.contains("patterns") || !jq["patterns"].is_array() || jq["patterns"].empty()) {
                throw std::runtime_error("cue '" + r.key + "' wajib punya 'patterns' non-empty");
            }
            for (const auto& p : jq["patterns"]) {
                if (!p.is_string() || p.get<std::string>().empty()) {
                    throw std::runtime_error("cue '" + r.key + "': pattern harus string non-empty");
                }
                r.patterns.push_back(p.get<std::string>());
            }
            cfg.cues.push_back(std::move(r));
        }
    }
    return cfg;
}

ClauseAttentionConfig parse_clause_attention(const json& ja) {
    if (!ja.is_object()) throw std::runtime_error("clause_attention harus object");
    ClauseAttentionConfig cfg;
    cfg.enabled           = ja.value("enabled", false);
    cfg.temperature       = ja.value("temperature", 0.25f);
    cfg.self_weight       = ja.value("self_weight", 0.75f);
    cfg.min_similarity    = ja.value("min_similarity", 0.25f);
    cfg.inherit_cues      = ja.value("inherit_cues", true);
    cfg.min_cue_attention = ja.value("min_cue_attention", 0.40f);
    if (!std::isfinite(cfg.temperature) || cfg.temperature <= 0.0f ||
        !std::isfinite(cfg.self_weight) || cfg.self_weight < 0.0f || cfg.self_weight > 1.0f ||
        !std::isfinite(cfg.min_similarity) || cfg.min_similarity < -1.0f || cfg.min_similarity > 1.0f ||
        !std::isfinite(cfg.min_cue_attention) || cfg.min_cue_attention < 0.0f || cfg.min_cue_attention > 1.0f) {
        throw std::runtime_error("parameter clause_attention di luar rentang valid");
    }
    return cfg;
}

IntentModulator parse_modulator(const json& jm, const std::string& intent_key) {
    if (!jm.is_object()) throw std::runtime_error(intent_key + ": modulator harus object");
    IntentModulator m;
    m.key = jm.value("key", "");
    if (m.key.empty()) throw std::runtime_error(intent_key + ": modulator tanpa 'key'");

    const std::string src = jm.value("source", "intent");
    if (src == "intent")      m.source = ModulatorSource::Intent;
    else if (src == "state")  m.source = ModulatorSource::State;
    else throw std::runtime_error(intent_key + ": modulator source harus 'intent' atau 'state'");

    m.min_score        = jm.value("min_score", 0.0f);
    m.require_accepted = jm.value("require_accepted", false);
    m.delta            = jm.value("delta", 0.0f);
    m.weight           = jm.value("weight", 0.0f);
    m.same_clause      = jm.value("same_clause", false);
    if (!std::isfinite(m.min_score) || m.min_score < -1.0f || m.min_score > 1.0f ||
        !std::isfinite(m.delta) || !std::isfinite(m.weight)) {
        throw std::runtime_error(intent_key + ": nilai numerik modulator tidak valid");
    }
    if (m.source == ModulatorSource::State) {
        m.state_op = jm.contains("op") ? parse_op(jm["op"].get<std::string>()) : StateOp::Eq;
        if (m.state_op != StateOp::Exists && m.state_op != StateOp::NotExists) {
            if (!jm.contains("value")) throw std::runtime_error(intent_key + ": modulator state butuh 'value'");
            m.state_value = value_to_string(jm["value"]);
        }
    }
    return m;
}

bool is_valid_alias_name(const std::string& s) {
    if (s.empty() || s.rfind("state.", 0) == 0) return false;
    for (unsigned char c : s) {
        if (!std::isalnum(c) && c != '_' && c != '.' && c != '-') return false;
    }
    return true;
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

ExecutionPolicy parse_policy(const std::string& s, bool allow_inherit, const std::string& ctx) {
    if (s == "auto") return ExecutionPolicy::Auto;
    if (s == "confirm" || s == "require_confirmation") return ExecutionPolicy::RequireConfirmation;
    if (s == "deny") return ExecutionPolicy::Deny;
    if (allow_inherit && s == "inherit") return ExecutionPolicy::Inherit;
    throw std::runtime_error(ctx + ": policy tidak valid '" + s + "'");
}

void validate_intent_refs(const StateTrigger& trig,
                          const std::unordered_map<std::string, size_t>& index,
                          const std::string& ctx) {
    for (const auto& c : trig.conditions) {
        if (c.source == ConditionSource::Intent && index.find(c.key) == index.end()) {
            throw std::runtime_error(ctx + ": mereferensikan intent tidak dikenal '" + c.key + "'");
        }
    }
}

ActionsPhaseConfig parse_phase5_actions(const json& p5,
                                        const std::unordered_map<std::string, size_t>& index) {
    if (!p5.is_object()) throw std::runtime_error("phase_5_actions harus object");
    ActionsPhaseConfig cfg;
    cfg.configured                 = true;
    cfg.enabled                    = p5.value("enabled", true);
    cfg.allow_external_programs    = p5.value("allow_external_programs", false);
    cfg.default_timeout_ms         = p5.value("default_timeout_ms", 5000);
    cfg.max_output_bytes           = p5.value("max_output_bytes", size_t{65536});
    cfg.max_actions_per_run        = p5.value("max_actions_per_run", 8);
    cfg.write_diagnostics_to_state = p5.value("write_diagnostics_to_state", true);
    cfg.expand_args_with_aliases   = p5.value("expand_args_with_aliases", true);

    if (p5.contains("default_function_policy")) {
        cfg.default_function_policy = parse_policy(
            p5["default_function_policy"].get<std::string>(), false, "phase_5_actions.default_function_policy");
    }
    if (p5.contains("default_program_policy")) {
        cfg.default_program_policy = parse_policy(
            p5["default_program_policy"].get<std::string>(), false, "phase_5_actions.default_program_policy");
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
            if (!seen.insert(a.name).second) {
                throw std::runtime_error("phase_5_actions: nama action duplikat '" + a.name + "'");
            }
            const std::string kind = ja.value("kind", "function");
            if (kind == "function")      a.kind = ActionKind::Function;
            else if (kind == "program")  a.kind = ActionKind::Program;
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
            a.working_dir      = ja.value("working_dir", "");
            a.timeout_ms       = ja.value("timeout_ms", 0);
            a.priority         = ja.value("priority", 0);
            a.output_state_key = ja.value("output_state_key", "");
            a.trim_output      = ja.value("trim_output", true);
            a.description      = ja.value("description", "");
            if (a.timeout_ms < 0) throw std::runtime_error("action '" + a.name + "': timeout_ms harus >= 0");
            if (ja.contains("policy")) {
                a.policy = parse_policy(ja["policy"].get<std::string>(), true, "action '" + a.name + "'");
            }
            if (ja.contains("conditions")) {
                const std::string match = ja.value("match", "all");
                if (match != "all" && match != "any") {
                    throw std::runtime_error("action '" + a.name + "': match harus 'all' atau 'any'");
                }
                a.trigger.match_any = (match == "any");
                if (!ja["conditions"].is_array() || ja["conditions"].empty()) {
                    throw std::runtime_error("action '" + a.name + "': conditions harus array non-empty");
                }
                for (const auto& jc : ja["conditions"]) {
                    a.trigger.conditions.push_back(parse_condition(jc, "action '" + a.name + "'"));
                }
                validate_intent_refs(a.trigger, index, "action '" + a.name + "'");
            }
            cfg.actions.push_back(std::move(a));
        }
    }
    return cfg;
}

InjectPhaseConfig parse_phase6_inject(const json& p6,
                                      const std::unordered_map<std::string, size_t>& index) {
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
                const std::string match = jr.value("match", "all");
                if (match != "all" && match != "any") {
                    throw std::runtime_error("inject rule '" + r.name + "': match harus 'all' atau 'any'");
                }
                r.trigger.match_any = (match == "any");
                if (!jr["conditions"].is_array() || jr["conditions"].empty()) {
                    throw std::runtime_error("inject rule '" + r.name + "': conditions harus array non-empty");
                }
                for (const auto& jc : jr["conditions"]) {
                    r.trigger.conditions.push_back(parse_condition(jc, "inject rule '" + r.name + "'"));
                }
                validate_intent_refs(r.trigger, index, "inject rule '" + r.name + "'");
            }
            cfg.rules.push_back(std::move(r));
        }
    }
    return cfg;
}

void build_and_validate_graph(IntentDefinitionSet& set) {
    const size_t n = set.intents.size();
    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0; i < n; ++i) index[set.intents[i].key] = i;

    // Validasi referensi modulator (hubungan dua arah A <-> B diizinkan, self-ref ditolak)
    for (size_t i = 0; i < n; ++i) {
        for (const auto& m : set.intents[i].modulators) {
            if (m.source != ModulatorSource::Intent) continue;
            auto it = index.find(m.key);
            if (it == index.end()) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' modulator mereferensikan intent tidak dikenal: '" + m.key + "'");
            }
            if (it->second == i) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' modulator mereferensikan dirinya sendiri");
            }
        }
    }

    std::vector<std::set<size_t>>   deps(n);
    std::vector<std::vector<size_t>> rev(n);
    std::vector<int> indeg(n, 0);

    for (size_t i = 0; i < n; ++i) {
        for (const auto& c : set.intents[i].trigger.conditions) {
            if (c.source != ConditionSource::Intent) continue;
            auto it = index.find(c.key);
            if (it == index.end()) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' mereferensikan intent tidak dikenal: '" + c.key + "'");
            }
            if (it->second == i) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' mereferensikan dirinya sendiri");
            }
            if (deps[i].insert(it->second).second) {
                rev[it->second].push_back(i);
                ++indeg[i];
            }
        }
    }

    std::set<size_t> ready;
    for (size_t i = 0; i < n; ++i)
        if (indeg[i] == 0) ready.insert(i);

    std::vector<int>    stage(n, 0);
    std::vector<size_t> order;
    order.reserve(n);

    while (!ready.empty()) {
        const size_t i = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(i);

        int s = 0;
        for (size_t d : deps[i]) s = std::max(s, stage[d] + 1);
        stage[i] = s;

        for (size_t dependent : rev[i])
            if (--indeg[dependent] == 0) ready.insert(dependent);
    }

    if (order.size() != n) {
        std::string cyclic;
        for (size_t i = 0; i < n; ++i)
            if (indeg[i] > 0) cyclic += set.intents[i].key + ", ";
        throw std::runtime_error("dependensi intent siklik: " + cyclic);
    }

    for (size_t i = 0; i < n; ++i) set.intents[i].stage = stage[i];
    set.evaluation_order = std::move(order);
}

IntentDefinitionSet parse_definitions_v5(const json& j) {
    static const std::set<std::string> kAllowedRoot = {
        "version", "phase_0_preprocess", "phase_1_classify",
        "phase_2_modulate", "phase_3_triggers", "phase_4_enrich",
        "phase_5_actions", "phase_6_inject"
    };
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (kAllowedRoot.count(it.key()) == 0) {
            throw std::runtime_error("version 5: field root tidak dikenal '" + it.key() +
                "' (gunakan phase_0_preprocess..phase_6_inject)");
        }
    }

    IntentDefinitionSet set;
    set.calibration.centering = true;

    // [Phase 0] Preprocess
    if (j.contains("phase_0_preprocess")) {
        const auto& p0 = j["phase_0_preprocess"];
        if (!p0.is_object()) throw std::runtime_error("phase_0_preprocess harus object");
        for (const char* forbidden : {"intents", "calibration", "rules", "gates", "derived", "by_intent"}) {
            if (p0.contains(forbidden)) {
                throw std::runtime_error(std::string("phase_0_preprocess tidak boleh berisi '") + forbidden + "'");
            }
        }
        set.preprocessing = parse_preprocessing(p0);
    }

    std::unordered_map<std::string, size_t> index;
    std::set<std::string> phase1_keys;

    // [Phase 1] Classify
    if (j.contains("phase_1_classify")) {
        const auto& p1 = j["phase_1_classify"];
        if (!p1.is_object()) throw std::runtime_error("phase_1_classify harus object");
        for (const char* forbidden : {"trigger", "rules", "gates", "derived", "by_intent", "modulators"}) {
            if (p1.contains(forbidden)) {
                throw std::runtime_error(std::string("phase_1_classify tidak boleh berisi '") + forbidden + "'");
            }
        }
        if (p1.contains("defaults")) {
            const auto& d = p1["defaults"];
            if (!d.is_object()) throw std::runtime_error("phase_1_classify.defaults harus object");
            if (d.contains("modulation_passes")) {
                throw std::runtime_error("modulation_passes harus diatur di phase_2_modulate.passes");
            }
            set.default_threshold = d.value("threshold", 0.6f);
            set.default_top_k     = d.value("top_k", 3);
        }
        if (!std::isfinite(set.default_threshold) ||
            set.default_threshold < -1.0f || set.default_threshold > 1.0f) {
            throw std::runtime_error("phase_1_classify.defaults.threshold harus di rentang [-1, 1]");
        }
        if (set.default_top_k < 1) {
            throw std::runtime_error("phase_1_classify.defaults.top_k harus >= 1");
        }
        if (p1.contains("calibration")) {
            const auto& jc = p1["calibration"];
            if (!jc.is_object()) throw std::runtime_error("phase_1_classify.calibration harus object");
            set.calibration.centering = jc.value("centering", true);
            if (jc.contains("background_examples")) {
                if (!jc["background_examples"].is_array()) {
                    throw std::runtime_error("calibration.background_examples harus array");
                }
                for (const auto& b : jc["background_examples"]) {
                    if (!b.is_string() || b.get<std::string>().empty()) {
                        throw std::runtime_error("calibration.background_examples harus string non-empty");
                    }
                    set.calibration.background_examples.push_back(b.get<std::string>());
                }
            }
        }
        if (p1.contains("clause_attention")) {
            set.calibration.centering = p1.contains("calibration") ? set.calibration.centering : true;
            set.clause_attention = parse_clause_attention(p1["clause_attention"]);
        }
        if (p1.contains("intents")) {
            if (!p1["intents"].is_array()) throw std::runtime_error("phase_1_classify.intents harus array");
            for (const auto& ji : p1["intents"]) {
                if (!ji.is_object()) throw std::runtime_error("item phase_1_classify.intents harus object");
                IntentDefinition def;
                def.key = ji.value("key", "");
                if (def.key.empty()) throw std::runtime_error("phase_1_classify.intents: intent tanpa 'key'");
                if (index.count(def.key)) {
                    throw std::runtime_error("key intent duplikat: '" + def.key + "'");
                }
                for (const char* forbidden : {"trigger", "modulators", "state_enrichment"}) {
                    if (ji.contains(forbidden)) {
                        throw std::runtime_error("phase_1_classify '" + def.key +
                            "' tidak boleh berisi '" + forbidden + "' (pisahkan ke phase-nya)");
                    }
                }
                if (!ji.contains("examples") || !ji["examples"].is_array() || ji["examples"].empty()) {
                    throw std::runtime_error("phase_1_classify '" + def.key + "' wajib punya 'examples' non-empty");
                }
                for (const auto& e : ji["examples"]) {
                    if (!e.is_string() || e.get<std::string>().empty()) {
                        throw std::runtime_error(def.key + ": example harus string non-empty");
                    }
                    def.examples.push_back(e.get<std::string>());
                }
                if (ji.contains("negative_examples")) {
                    if (!ji["negative_examples"].is_array()) {
                        throw std::runtime_error(def.key + ": negative_examples harus array");
                    }
                    for (const auto& e : ji["negative_examples"]) {
                        if (!e.is_string() || e.get<std::string>().empty()) {
                            throw std::runtime_error(def.key + ": negative_example harus string non-empty");
                        }
                        def.negative_examples.push_back(e.get<std::string>());
                    }
                }
                def.role      = ji.value("role", "domain");
                def.parent    = ji.value("parent", "");
                def.threshold = ji.value("threshold", set.default_threshold);
                if (!std::isfinite(def.threshold) || def.threshold < -1.0f || def.threshold > 1.0f) {
                    throw std::runtime_error(def.key + ": threshold harus di rentang [-1, 1]");
                }
                if (ji.contains("metadata")) {
                    def.metadata = parse_string_map(ji["metadata"], def.key + ".metadata");
                }
                index[def.key] = set.intents.size();
                phase1_keys.insert(def.key);
                set.intents.push_back(std::move(def));
            }
        }
    }

    // [Phase 3] Triggers (diparse sebelum Phase 2 divalidasi penuh agar stage-0 derived dikenali)
    if (j.contains("phase_3_triggers")) {
        const auto& p3 = j["phase_3_triggers"];
        if (!p3.is_object()) throw std::runtime_error("phase_3_triggers harus object");
        std::set<std::string> gated_targets;
        if (p3.contains("gates")) {
            if (!p3["gates"].is_array()) throw std::runtime_error("phase_3_triggers.gates harus array");
            for (const auto& jg : p3["gates"]) {
                if (!jg.is_object()) throw std::runtime_error("item phase_3_triggers.gates harus object");
                const std::string target = jg.value("target", "");
                if (target.empty()) throw std::runtime_error("phase_3_triggers.gates: item tanpa 'target'");
                if (!phase1_keys.count(target)) {
                    throw std::runtime_error("phase_3_triggers.gates: target '" + target +
                        "' tidak ada di phase_1_classify.intents");
                }
                if (!gated_targets.insert(target).second) {
                    throw std::runtime_error("phase_3_triggers.gates: target duplikat '" + target + "'");
                }
                StateTrigger trig;
                const std::string match = jg.value("match", "all");
                if (match != "all" && match != "any") {
                    throw std::runtime_error("gate '" + target + "': match harus 'all' atau 'any'");
                }
                trig.match_any = (match == "any");
                if (!jg.contains("conditions") || !jg["conditions"].is_array() || jg["conditions"].empty()) {
                    throw std::runtime_error("gate '" + target + "': conditions wajib non-empty");
                }
                for (const auto& jc : jg["conditions"]) {
                    trig.conditions.push_back(parse_condition(jc, target));
                }
                set.intents[index[target]].trigger = std::move(trig);
            }
        }
        if (p3.contains("derived")) {
            if (!p3["derived"].is_array()) throw std::runtime_error("phase_3_triggers.derived harus array");
            for (const auto& jd : p3["derived"]) {
                if (!jd.is_object()) throw std::runtime_error("item phase_3_triggers.derived harus object");
                IntentDefinition def;
                def.key = jd.value("key", "");
                if (def.key.empty()) throw std::runtime_error("phase_3_triggers.derived: item tanpa 'key'");
                if (index.count(def.key)) {
                    throw std::runtime_error("key intent duplikat: '" + def.key + "'");
                }
                for (const char* forbidden : {"examples", "negative_examples", "modulators", "state_enrichment"}) {
                    if (jd.contains(forbidden)) {
                        throw std::runtime_error("phase_3_triggers.derived '" + def.key +
                            "' tidak boleh berisi '" + forbidden + "'");
                    }
                }
                const std::string match = jd.value("match", "all");
                if (match != "all" && match != "any") {
                    throw std::runtime_error("derived '" + def.key + "': match harus 'all' atau 'any'");
                }
                def.trigger.match_any = (match == "any");
                if (!jd.contains("conditions") || !jd["conditions"].is_array() || jd["conditions"].empty()) {
                    throw std::runtime_error("derived '" + def.key + "': conditions wajib non-empty");
                }
                for (const auto& jc : jd["conditions"]) {
                    def.trigger.conditions.push_back(parse_condition(jc, def.key));
                }
                def.role      = jd.value("role", "state");
                def.parent    = jd.value("parent", "");
                def.threshold = 0.0f;
                if (jd.contains("metadata")) {
                    def.metadata = parse_string_map(jd["metadata"], def.key + ".metadata");
                }
                index[def.key] = set.intents.size();
                set.intents.push_back(std::move(def));
            }
        }
    }

    // [Phase 2] Modulate
    if (j.contains("phase_2_modulate")) {
        const auto& p2 = j["phase_2_modulate"];
        if (!p2.is_object()) throw std::runtime_error("phase_2_modulate harus object");
        set.modulation_passes = p2.value("passes", 1);
        if (set.modulation_passes < 1 || set.modulation_passes > 5) {
            throw std::runtime_error("phase_2_modulate.passes harus di rentang [1, 5]");
        }
        if (p2.contains("rules")) {
            if (!p2["rules"].is_array()) throw std::runtime_error("phase_2_modulate.rules harus array");
            for (const auto& jr : p2["rules"]) {
                if (!jr.is_object()) throw std::runtime_error("item phase_2_modulate.rules harus object");
                if (!jr.contains("from") || !jr["from"].is_object()) {
                    throw std::runtime_error("phase_2_modulate.rules: 'from' (object) wajib ada");
                }
                if (!jr.contains("to")) {
                    throw std::runtime_error("phase_2_modulate.rules: 'to' wajib ada");
                }
                IntentModulator base = parse_modulator(jr["from"], "phase_2_modulate");
                base.delta       = jr.value("delta", 0.0f);
                base.weight      = jr.value("weight", 0.0f);
                base.same_clause = jr.value("same_clause", false);
                if (!std::isfinite(base.delta) || !std::isfinite(base.weight)) {
                    throw std::runtime_error("phase_2_modulate: delta/weight tidak valid");
                }
                if (base.source == ModulatorSource::State && (base.same_clause || base.weight != 0.0f)) {
                    throw std::runtime_error("phase_2_modulate: source 'state' tidak mendukung same_clause/weight");
                }
                std::vector<std::string> targets;
                if (jr["to"].is_string()) {
                    const std::string t = jr["to"].get<std::string>();
                    if (t.empty()) throw std::runtime_error("phase_2_modulate: 'to' tidak boleh kosong");
                    targets.push_back(t);
                } else if (jr["to"].is_array() && !jr["to"].empty()) {
                    for (const auto& jt : jr["to"]) {
                        if (!jt.is_string() || jt.get<std::string>().empty()) {
                            throw std::runtime_error("phase_2_modulate: elemen 'to' harus string non-empty");
                        }
                        targets.push_back(jt.get<std::string>());
                    }
                } else {
                    throw std::runtime_error("phase_2_modulate: 'to' harus string atau array non-empty");
                }
                for (const auto& target : targets) {
                    if (!phase1_keys.count(target)) {
                        throw std::runtime_error("phase_2_modulate: target '" + target +
                            "' harus merupakan intent di phase_1_classify");
                    }
                    set.intents[index[target]].modulators.push_back(base);
                }
            }
        }
    }

    // [Phase 4] Enrich
    if (j.contains("phase_4_enrich")) {
        const auto& p4 = j["phase_4_enrich"];
        if (!p4.is_object()) throw std::runtime_error("phase_4_enrich harus object");
        set.emit_diagnostics = p4.value("emit_diagnostics", true);
        if (p4.contains("by_intent")) {
            if (!p4["by_intent"].is_object()) throw std::runtime_error("phase_4_enrich.by_intent harus object");
            for (auto it = p4["by_intent"].begin(); it != p4["by_intent"].end(); ++it) {
                auto idx_it = index.find(it.key());
                if (idx_it == index.end()) {
                    throw std::runtime_error("phase_4_enrich.by_intent: intent tidak dikenal '" + it.key() + "'");
                }
                set.intents[idx_it->second].state_enrichment =
                    parse_string_map(it.value(), "phase_4_enrich.by_intent." + it.key());
            }
        }
    }

    // [Phase 5] Actions (opsional)
    if (j.contains("phase_5_actions")) {
        set.actions = parse_phase5_actions(j["phase_5_actions"], index);
    }

    // [Phase 6] Inject & Aliases (opsional)
    if (j.contains("phase_6_inject")) {
        set.inject = parse_phase6_inject(j["phase_6_inject"], index);
    }

    if (set.intents.empty()) {
        throw std::runtime_error("version 5: minimal harus mendefinisikan intent di phase_1_classify atau phase_3_triggers.derived");
    }

    build_and_validate_graph(set);

    // Modulator intent hanya boleh memakai intent Phase 1 atau derived stage 0 (state-only).
    for (const auto& def : set.intents) {
        for (const auto& m : def.modulators) {
            if (m.source != ModulatorSource::Intent) continue;
            const auto& src_def = set.intents[index[m.key]];
            if (!src_def.has_text() && src_def.stage > 0) {
                throw std::runtime_error("phase_2_modulate: sumber '" + m.key +
                    "' adalah derived intent stage > 0; hanya intent phase_1 atau derived stage 0 yang didukung");
            }
        }
    }
    return set;
}

} // namespace

// =============================================================================
// EVALUASI
// =============================================================================
bool evaluate_condition(const TriggerCondition& c, const SystemState& s, const ActivationMap& act) {
    if (c.source == ConditionSource::Intent) {
        auto it = act.find(c.key);
        const bool accepted = (it != act.end()) && it->second.accepted;
        if (c.op == StateOp::Active)    return accepted && it->second.score >= c.min_score;
        if (c.op == StateOp::NotActive) return !accepted;
        return false;
    }

    const bool has = s.has(c.key);
    if (c.op == StateOp::Exists)    return has;
    if (c.op == StateOp::NotExists) return !has;
    // "ne" terhadap state yang tidak ada bernilai true (nilai default != c.value).
    if (!has) return c.op == StateOp::Ne;

    const std::string v = s.get_string(c.key);
    double a = 0.0, b = 0.0;
    const bool numeric = as_number(v, a) && as_number(c.value, b);

    switch (c.op) {
        case StateOp::Eq:       return numeric ? (a == b) : (v == c.value);
        case StateOp::Ne:       return numeric ? (a != b) : (v != c.value);
        case StateOp::Gt:       return numeric && a >  b;
        case StateOp::Ge:       return numeric && a >= b;
        case StateOp::Lt:       return numeric && a <  b;
        case StateOp::Le:       return numeric && a <= b;
        case StateOp::Contains: return v.find(c.value) != std::string::npos;
        default:                return false;
    }
}

bool evaluate_trigger(const StateTrigger& t, const SystemState& s, const ActivationMap& act) {
    if (t.empty()) return false;
    if (t.match_any) {
        for (const auto& c : t.conditions)
            if (evaluate_condition(c, s, act)) return true;
        return false;
    }
    for (const auto& c : t.conditions)
        if (!evaluate_condition(c, s, act)) return false;
    return true;
}

bool evaluate_condition(const TriggerCondition& c, const SystemState& s) {
    static const ActivationMap kEmpty;
    return evaluate_condition(c, s, kEmpty);
}
bool evaluate_trigger(const StateTrigger& t, const SystemState& s) {
    static const ActivationMap kEmpty;
    return evaluate_trigger(t, s, kEmpty);
}

// =============================================================================
// DEFINITION SET
// =============================================================================
const IntentDefinition* IntentDefinitionSet::find(const std::string& key) const {
    for (const auto& d : intents)
        if (d.key == key) return &d;
    return nullptr;
}

IntentDefinitionSet parse_definitions(const std::string& json_text) {
    json j = json::parse(json_text);
    if (!j.is_object()) throw std::runtime_error("root harus object");

    const int version = j.value("version", 3);
    if (version == 5) {
        return parse_definitions_v5(j);
    }
    if (version != 2 && version != 3 && version != 4) {
        throw std::runtime_error("version skema harus 2, 3, 4, atau 5");
    }

    IntentDefinitionSet set;
    set.calibration.centering = (version >= 4);
    if (j.contains("defaults")) {
        const auto& d = j["defaults"];
        set.default_threshold = d.value("threshold", 0.6f);
        set.default_top_k     = d.value("top_k", 3);
        set.modulation_passes = d.value("modulation_passes", 1);
    }
    if (!std::isfinite(set.default_threshold) ||
        set.default_threshold < -1.0f || set.default_threshold > 1.0f) {
        throw std::runtime_error("defaults.threshold harus di rentang [-1, 1]");
    }
    if (set.default_top_k < 1) throw std::runtime_error("defaults.top_k harus >= 1");
    if (set.modulation_passes < 1 || set.modulation_passes > 5) {
        throw std::runtime_error("defaults.modulation_passes harus di rentang [1, 5]");
    }

    if (j.contains("preprocessing")) {
        set.preprocessing = parse_preprocessing(j["preprocessing"]);
    }
    if (j.contains("calibration")) {
        const auto& jc = j["calibration"];
        if (!jc.is_object()) throw std::runtime_error("calibration harus object");
        set.calibration.centering = jc.value("centering", set.calibration.centering);
        if (jc.contains("background_examples")) {
            for (const auto& b : jc["background_examples"]) {
                if (!b.is_string() || b.get<std::string>().empty()) {
                    throw std::runtime_error("calibration.background_examples harus string non-empty");
                }
                set.calibration.background_examples.push_back(b.get<std::string>());
            }
        }
    }
    if (j.contains("clause_attention")) {
        set.clause_attention = parse_clause_attention(j["clause_attention"]);
    }

    if (!j.contains("intents") || !j["intents"].is_array()) {
        throw std::runtime_error("field 'intents' (array) wajib ada");
    }

    std::set<std::string> seen;
    for (const auto& ji : j["intents"]) {
        IntentDefinition def;
        def.key = ji.value("key", "");
        if (def.key.empty()) throw std::runtime_error("intent tanpa 'key'");
        if (!seen.insert(def.key).second) {
            throw std::runtime_error("key intent duplikat: '" + def.key + "'");
        }

        def.role = ji.value("role", "domain");
        if (ji.contains("examples")) {
            if (!ji["examples"].is_array()) {
                throw std::runtime_error(def.key + ": examples harus array");
            }
            for (const auto& e : ji["examples"]) {
                if (!e.is_string() || e.get<std::string>().empty()) {
                    throw std::runtime_error(def.key + ": example harus string non-empty");
                }
                def.examples.push_back(e.get<std::string>());
            }
        }
        if (ji.contains("negative_examples")) {
            if (!ji["negative_examples"].is_array()) {
                throw std::runtime_error(def.key + ": negative_examples harus array");
            }
            for (const auto& e : ji["negative_examples"]) {
                if (!e.is_string() || e.get<std::string>().empty()) {
                    throw std::runtime_error(def.key + ": negative_example harus string non-empty");
                }
                def.negative_examples.push_back(e.get<std::string>());
            }
        }
        if (ji.contains("modulators")) {
            if (!ji["modulators"].is_array()) {
                throw std::runtime_error(def.key + ": modulators harus array");
            }
            for (const auto& jm : ji["modulators"]) {
                def.modulators.push_back(parse_modulator(jm, def.key));
            }
        }

        if (ji.contains("trigger")) {
            const auto& jt = ji["trigger"];
            const std::string match = jt.value("match", "all");
            if (match != "all" && match != "any") {
                throw std::runtime_error(def.key + ": trigger.match harus 'all' atau 'any'");
            }
            def.trigger.match_any = (match == "any");
            if (!jt.contains("conditions") || !jt["conditions"].is_array() ||
                jt["conditions"].empty()) {
                throw std::runtime_error(def.key + ": trigger.conditions wajib non-empty");
            }
            for (const auto& jc : jt["conditions"]) {
                def.trigger.conditions.push_back(parse_condition(jc, def.key));
            }
        }

        if (!def.has_text() && !def.has_trigger()) {
            throw std::runtime_error(def.key + ": intent wajib punya 'examples' atau 'trigger'");
        }

        const float def_threshold = def.has_text() ? set.default_threshold : 0.0f;
        def.threshold = ji.value("threshold", def_threshold);
        if (!std::isfinite(def.threshold) || def.threshold < -1.0f || def.threshold > 1.0f) {
            throw std::runtime_error(def.key + ": threshold harus di rentang [-1, 1]");
        }

        def.parent = ji.value("parent", "");
        if (ji.contains("metadata")) {
            def.metadata = parse_string_map(ji["metadata"], def.key + ".metadata");
        }
        if (ji.contains("state_enrichment")) {
            def.state_enrichment =
                parse_string_map(ji["state_enrichment"], def.key + ".state_enrichment");
        }

        set.intents.push_back(std::move(def));
    }

    // =========================================================================
    // GRAF DEPENDENSI INTENT → validasi + topological sort + hitung stage
    // =========================================================================
    build_and_validate_graph(set);
    return set;
}

IntentDefinitionSet load_definitions_from_json(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("tidak bisa membuka file definisi: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    try {
        return parse_definitions(ss.str());
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

} // namespace simulacrum::intent