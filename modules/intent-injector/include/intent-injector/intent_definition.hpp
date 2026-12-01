#pragma once
#include "intent-injector/intent_types.hpp"
#include "intent-injector/text_preprocessor.hpp"
#include "intent-injector/variable_alias.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// TRIGGER — kondisi state ATAU aktivasi intent lain (filter bertahap)
// =============================================================================
enum class ConditionSource { State, Intent };

enum class StateOp {
    Exists, NotExists, Eq, Ne, Gt, Ge, Lt, Le, Contains,
    Active, NotActive   // khusus source = Intent
};

struct TriggerCondition {
    std::string     key;                 // state key ATAU intent key
    StateOp         op = StateOp::Eq;
    std::string     value;               // hanya untuk op state
    ConditionSource source = ConditionSource::State;
    float           min_score = 0.0f;    // hanya untuk op Active
};

// Kompatibilitas dengan kode/tests lama
using StateCondition = TriggerCondition;

struct StateTrigger {
    std::vector<TriggerCondition> conditions;
    bool match_any = false;   // false = ALL, true = ANY
    bool empty() const { return conditions.empty(); }
};

// Status aktivasi intent yang sudah dievaluasi (untuk kondisi source=intent)
struct IntentActivation {
    bool  accepted = false;
    float score    = 0.0f;
};
using ActivationMap = std::unordered_map<std::string, IntentActivation>;

bool evaluate_condition(const TriggerCondition& c, const SystemState& s, const ActivationMap& act);
bool evaluate_trigger(const StateTrigger& t, const SystemState& s, const ActivationMap& act);

// Overload lama: state-only (intent dianggap tidak aktif)
bool evaluate_condition(const TriggerCondition& c, const SystemState& s);
bool evaluate_trigger(const StateTrigger& t, const SystemState& s);

// =============================================================================
// MODULATOR — saling menguatkan (+) & melemahkan (-) antar intent / state
// =============================================================================
enum class ModulatorSource { Intent, State };

struct IntentModulator {
    ModulatorSource source           = ModulatorSource::Intent;
    std::string     key;
    StateOp         state_op         = StateOp::Eq;
    std::string     state_value;
    float           min_score        = 0.0f;
    bool            require_accepted = false;
    float           delta            = 0.0f;
    float           weight           = 0.0f;
    bool            same_clause      = false;
};

struct CalibrationConfig {
    bool                     centering = false;
    std::vector<std::string> background_examples;
};

struct ClauseAttentionConfig {
    bool  enabled           = false;
    float temperature       = 0.25f;
    float self_weight       = 0.75f;
    float min_similarity    = 0.25f;
    bool  inherit_cues      = true;
    float min_cue_attention = 0.40f;
};

// =============================================================================
// PHASE 5 (ACTIONS) & PHASE 6 (INJECT + ALIASES) — opsional di JSON v5
// =============================================================================
enum class ActionKind { Function, Program };

enum class ExecutionPolicy {
    Inherit,             // Gunakan default policy dari config
    Auto,                // Jalankan otomatis
    RequireConfirmation, // Tahan & minta konfirmasi sebelum eksekusi
    Deny                 // Tolak / blokir
};

inline const char* action_kind_name(ActionKind k) {
    switch (k) {
        case ActionKind::Function: return "function";
        case ActionKind::Program:  return "program";
    }
    return "unknown";
}

inline const char* execution_policy_name(ExecutionPolicy p) {
    switch (p) {
        case ExecutionPolicy::Inherit:             return "inherit";
        case ExecutionPolicy::Auto:                return "auto";
        case ExecutionPolicy::RequireConfirmation: return "confirm";
        case ExecutionPolicy::Deny:                return "deny";
    }
    return "unknown";
}

struct ActionSpec {
    std::string                        name;
    ActionKind                         kind = ActionKind::Function;
    std::string                        target;
    std::vector<std::string>           args;
    std::map<std::string, std::string> named_args;
    std::string                        working_dir;
    ExecutionPolicy                    policy = ExecutionPolicy::Inherit;
    int                                timeout_ms = 0;
    int                                priority = 0;
    std::string                        output_state_key;
    bool                               trim_output = true;
    std::string                        description;
    StateTrigger                       trigger;
};

struct ActionsPhaseConfig {
    bool                     configured                 = false;
    bool                     enabled                    = true;
    ExecutionPolicy          default_function_policy    = ExecutionPolicy::Auto;
    ExecutionPolicy          default_program_policy     = ExecutionPolicy::RequireConfirmation;
    bool                     allow_external_programs    = false;
    std::vector<std::string> allowed_programs;
    int                      default_timeout_ms         = 5000;
    size_t                   max_output_bytes           = 65536;
    int                      max_actions_per_run        = 8;
    bool                     write_diagnostics_to_state = true;
    bool                     expand_args_with_aliases   = true;
    std::vector<ActionSpec>  actions;
};

struct InjectionRuleSpec {
    std::string  name;
    std::string  template_text;
    int          priority = 0;
    std::string  group = "prefix"; // "prefix" | "suffix"
    std::string  open_tag;
    std::string  close_tag;
    StateTrigger trigger;          // kosong = selalu aktif
};

struct InjectPhaseConfig {
    bool                           configured            = false;
    bool                           enabled               = true;
    std::string                    position              = "prefix"; // prefix|suffix|wrap|replace|custom
    size_t                         max_instruction_chars = 0;        // 0 = tanpa batas (cocok teks panjang)
    int                            max_active_rules      = 4;
    std::string                    separator             = "\n";
    std::string                    custom_template;
    std::string                    default_open_tag      = "[INSTRUKSI]";
    std::string                    default_close_tag;
    bool                           expand_aliases        = true;
    size_t                         max_alias_depth       = 8;
    std::vector<AliasDefinition>   aliases;
    std::vector<InjectionRuleSpec> rules;
};

// =============================================================================
// INTENT DEFINITION
// =============================================================================
struct IntentDefinition {
    std::string              key;
    std::string              role = "domain";
    std::vector<std::string> examples;
    std::vector<std::string> negative_examples;
    float                    threshold = 0.6f;
    std::string              parent;
    std::map<std::string, std::string> metadata;
    std::map<std::string, std::string> state_enrichment;
    StateTrigger             trigger;
    std::vector<IntentModulator> modulators;
    int                      stage = 0;   // dihitung loader dari graf dependensi

    bool has_text()    const { return !examples.empty(); }
    bool has_trigger() const { return !trigger.empty(); }
};

struct IntentDefinitionSet {
    float default_threshold = 0.6f;
    int   default_top_k     = 3;
    int   modulation_passes = 1;
    bool  emit_diagnostics  = true;
    PreprocessingConfig   preprocessing;
    CalibrationConfig     calibration;
    ClauseAttentionConfig clause_attention;
    std::vector<IntentDefinition> intents;

    // Opsional (skema v5): Phase 5 (Actions) & Phase 6 (Inject + Aliases)
    ActionsPhaseConfig actions;
    InjectPhaseConfig  inject;

    // Urutan evaluasi topologis (dependensi lebih dulu), deterministik.
    std::vector<size_t> evaluation_order;

    const IntentDefinition* find(const std::string& key) const;
};

// Loader JSON v2/v3/v4/v5 — melempar std::runtime_error bila tidak valid,
// termasuk referensi intent tak dikenal dan dependensi siklik.
IntentDefinitionSet parse_definitions(const std::string& json_text);
IntentDefinitionSet load_definitions_from_json(const std::string& path);

} // namespace simulacrum::intent