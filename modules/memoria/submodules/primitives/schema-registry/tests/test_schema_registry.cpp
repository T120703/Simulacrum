#include "memoria/schema_registry/schema_registry.hpp"

#include <iostream>
#include <stdexcept>

using namespace simulacrum::memoria;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

void test_builtins_and_governance() {
    SchemaRegistry registry;
    auto load_result = registry.load_builtin_defaults();
    require(load_result.ok(), load_result.error_message.c_str());
    for (const auto* id : {"persona.identity", "persona.style", "persona.trait", "instruction.system",
                           "instruction.policy", "instruction.workflow", "atomic.decision", "atomic.preference",
                           "atomic.fact", "atomic.state", "atomic.procedure", "atomic.doc_anchor", "episode"}) {
        require(registry.find_template(id) != nullptr, "builtin template exists");
    }
    const auto* persona = registry.find_sector("persona");
    const auto* episode = registry.find_sector("episode");
    require(persona && persona->residency == ResidencyTier::PinnedRam && !persona->searchable,
            "persona sector policy");
    require(episode && episode->residency == ResidencyTier::Cold && !episode->searchable,
            "episode sector policy");

    auto materialized = registry.materialize_and_validate("instruction.policy", Json{
        {"metadata", {{"trigger_keys", {"action:fs_write"}}}},
        {"llm_content", {{"title", "Write guard"}, {"text", "Ask first"}, {"rationale", "Safety"}}}});
    require(materialized.ok(), "instruction policy materialization");
    MemoryRecord record;
    record.system.template_id = "instruction.policy";
    record.system.memory_id = "I-1";
    record.metadata = materialized.value.metadata;
    record.llm_content = materialized.value.llm_content;
    const auto governance = registry.project_governance("instruction.policy", record);
    require(governance.activation == ActivationMode::Match && governance.effect == PolicyEffect::Block &&
            governance.write_guard == WriteGuard::Protected && governance.pinned &&
            governance.trigger_keys.size() == 1, "governance projected from metadata and sector");
    require(registry.render_record(record, RenderMode::Compact).find("Alasan") == std::string::npos,
            "compact render omits full-only rationale");
    require(registry.render_record(record, RenderMode::Full).find("Alasan: Safety") != std::string::npos,
            "full render includes rationale");
    require(!registry.render_item(record).empty(), "item render exists");
}

void test_validation_extraction_and_json_v1_v2() {
    SchemaRegistry registry;
    require(registry.add_definitions_from_json(SchemaRegistry::builtin_default_json()).ok(), "load built-in JSON");
    require(registry.compile().ok(), "compile built-in JSON");
    auto decision = registry.materialize_and_validate("atomic.decision", Json{
        {"metadata", {{"topic_id", "T-1"}}},
        {"llm_content", {{"topic_label", "Memoria"}, {"text", "MRL 256d"}}}});
    require(decision.ok(), decision.error_message.c_str());
    MemoryRecord record;
    record.system.template_id = "atomic.decision";
    record.system.sector_id = "decision";
    record.system.memory_id = "M-1";
    record.system.epistemic = EpistemicLevel::UserFact;
    record.metadata = decision.value.metadata;
    record.llm_content = decision.value.llm_content;
    require(registry.extract_embed_title("atomic.decision", record) == "Memoria - Keputusan",
            "extract embed title fields");
    require(registry.extract_embed_text("atomic.decision", record) == "MRL 256d", "extract embed fields");
    require(!registry.extract_search_metadata("atomic.decision", record).empty(), "extract search metadata");

    auto missing = registry.materialize_and_validate("persona.identity", Json::object());
    require(!missing && missing.status == MemoriaStatus::ErrorValidationFailed, "required fields enforced");
    auto invalid = registry.materialize_and_validate("persona.identity", Json{
        {"llm_content", {{"name", ""}, {"role", "r"}, {"text", "t"}}}});
    require(!invalid, "min_length enforced");

    SchemaRegistry v1;
    require(v1.add_definitions_from_json(R"({"version":1,"templates":{"legacy.fact":{
      "memory_system":{"storage_group":"legacy","searchable":true,"embed_fields":["llm_content.text"]},
      "fields":{"llm_content":{"text":{"type":"string","required":true}}},
      "render":{"item":"- {llm_content.text}"}}}})").ok(), "parse v1 schema");
    require(v1.compile().ok(), "compile v1 schema");
    require(v1.find_sector("legacy") && v1.find_sector("legacy")->residency == ResidencyTier::OnDemand,
            "v1 storage_group becomes sector");
    auto v1record = v1.materialize_and_validate("legacy.fact", Json{{"llm_content", {{"text", "legacy"}}}});
    require(v1record.ok(), "v1 template materializes");
}
}

int main() {
    try {
        test_builtins_and_governance();
        test_validation_extraction_and_json_v1_v2();
        std::cout << "[PASS] built-ins, governance, render, validation, extraction and v1/v2\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
