#pragma once
#include "consilium/intentio/types/intent_types.hpp"
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::consilium::intentio {
enum class ConditionSource { State,Intent,Group };
enum class StateOp { Exists,NotExists,Eq,Ne,Gt,Ge,Lt,Le,Contains,Active,NotActive };
struct TriggerCondition { std::string key; StateOp op=StateOp::Eq; std::string value; ConditionSource source=ConditionSource::State; float min_score=0; };
struct StateTrigger { std::vector<TriggerCondition> conditions; bool match_any=false; bool empty() const {return conditions.empty();} };
struct IntentActivation { bool accepted=false; float score=0; std::string group; };
using ActivationMap=std::map<std::string,IntentActivation>;
bool evaluate_condition(const TriggerCondition&,const SystemState&,const ActivationMap&);
bool evaluate_trigger(const StateTrigger&,const SystemState&,const ActivationMap&);
enum class GateMode { Deterministic,Lexical,Semantic,Hybrid,TriggerOnly };
struct ScoringConfig { float threshold=0.5f,min_margin=0; size_t top_k=3; bool use_reranker=false; };
struct GateConfig { std::string gate_id; int depth=0;std::string lane; GateMode mode=GateMode::Hybrid; StateTrigger when; ScoringConfig scoring; std::vector<std::string> packs; };
struct CalibrationConfig { bool centering=false; std::vector<std::string> background_examples; std::string example_prefix,query_prefix; size_t mrl_dimension=0; std::string fingerprint_policy="strict"; };
struct SplitConfig { bool enabled=false; std::vector<std::string> delimiters={";","?","!"}; std::vector<std::string> connectors; bool strip_leading=true; size_t min_clause_chars=1,max_units=8; };
struct EmitConfig { bool enabled=true; size_t max_emissions_per_turn=16,max_emissions_per_unit=4; bool expand_aliases=true,write_diagnostics_to_state=false;size_t max_alias_depth=16; };
struct IntentioConfig {
    std::string profile; int schema_version=1,max_depths=8,max_lanes_per_depth=8;
    size_t query_cache_size=128,max_open_packs=16,ram_budget_bytes=64*1024*1024;
    bool lexical_fallback=true,emit_diagnostics=false;
    CalibrationConfig embedding; SplitConfig split; EmitConfig emit;
    std::vector<GateConfig> gates;
    size_t frame_cache_size=0;
    std::optional<bool> semantic_fallback{};
};
enum class Residency { PinnedRam,OnDemand,Cold };
enum class EmitScope { PerUnit,Turn };
struct EmitRule {
    std::string name; EmittedKind kind=EmittedKind::Reply; EmitScope scope=EmitScope::PerUnit;
    StateTrigger when; std::string summary,topic_id,target_ref,profile,target,directive,parent_rule;
    float urgency=0.5f,importance=0.5f,social_expectation=0.5f;
    std::map<std::string,std::string> params,metadata;
    std::vector<std::string> depends_on_rules; bool depends_on_previous_clause=false;
};
struct DerivedIntent { std::string key; StateTrigger when; std::map<std::string,std::string> metadata; };
struct IntentPackConfig {
    int schema_version=1; std::string pack_id,group_id,storage; size_t ram_budget_bytes=0; bool read_only=false,file_backed=false; std::vector<std::string> intent_keys; Residency residency=Residency::OnDemand;
    struct Defaults {std::optional<float> threshold,min_margin;} defaults; std::map<std::string,std::string> cues,aliases;
    StateTrigger guards; std::map<std::string,StateTrigger> intent_guards; std::vector<DerivedIntent> derived;
    std::map<std::string,std::map<std::string,std::string>> enrich;
    std::vector<EmitRule> emit_rules;
};
struct IntentRecord {
    std::string key,pack_id; std::vector<std::string> patterns,examples,negative_examples;
    std::optional<float> threshold; std::map<std::string,std::string> metadata;
};
struct IntentDefinitionSet { IntentioConfig config; std::vector<IntentPackConfig> packs; std::vector<IntentRecord> records; };
IntentioConfig parse_intentio_config(const std::string&);
GateConfig parse_gate_config(const std::string&);
IntentPackConfig parse_pack_config(const std::string&);
std::vector<IntentRecord> parse_pack_records(const std::string&,const std::string& pack_id);
std::string serialize_pack_records(const std::vector<IntentRecord>&,const std::string& pack_id);
void build_intent_catalog(const IntentDefinitionSet&);
void validate_links(const IntentDefinitionSet&);
IntentDefinitionSet parse_definitions(const std::string&);
IntentDefinitionSet load_definitions_from_json(const std::string& path);
}
