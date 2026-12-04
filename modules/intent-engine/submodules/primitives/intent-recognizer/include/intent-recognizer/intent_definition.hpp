#pragma once
#include "intent-recognizer/intent_types.hpp"
#include "intent-recognizer/text_preprocessor.hpp"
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

    // Urutan evaluasi topologis (dependensi lebih dulu), deterministik.
    std::vector<size_t> evaluation_order;

    const IntentDefinition* find(const std::string& key) const;
};

struct DefinitionParseOptions {
    bool allow_extension_phases = false;
};

// Loader JSON v2/v3/v4/v5 (Phase 0..4). Melempar std::runtime_error bila tidak valid.
IntentDefinitionSet parse_definitions(const std::string& json_text,
                                      const DefinitionParseOptions& opts = {});
IntentDefinitionSet load_definitions_from_json(const std::string& path,
                                               const DefinitionParseOptions& opts = {});

StateTrigger parse_state_trigger_json(const std::string& json_object_text,
                                      const IntentDefinitionSet* defs_for_ref_check = nullptr,
                                      const std::string& context = "trigger");

} // namespace simulacrum::intent