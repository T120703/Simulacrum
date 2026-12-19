#include "memoria/pinned_cache/pinned_sector_cache.hpp"

#include <iostream>
#include <stdexcept>

using namespace simulacrum::memoria;

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

MemoryRecord make_record(SchemaRegistry& schema, const std::string& id,
                         const std::string& template_id, const Json& payload) {
    const auto materialized = schema.materialize_and_validate(template_id, payload);
    require(materialized.ok(), "schema materialization failed");
    const auto* tpl = schema.find_template(template_id);
    require(tpl != nullptr, "template lookup failed");
    MemoryRecord record;
    record.system.memory_id = id;
    record.system.template_id = template_id;
    record.system.sector_id = tpl->policy.sector_id;
    record.system.residency = schema.find_sector(record.system.sector_id)->residency;
    record.metadata = materialized.value.metadata;
    record.llm_content = materialized.value.llm_content;
    record.system.epistemic = materialized.value.resolved_epistemic;
    return record;
}

SchemaRegistry make_schema() {
    SchemaRegistry schema;
    require(schema.load_builtin_defaults().ok(), "builtin schema load failed");
    require(schema.compile().ok(), "schema compile failed");
    return schema;
}

void test_indexes_update_and_filter() {
    auto schema = make_schema();
    PinnedSectorCache cache;
    auto trait = make_record(schema, "P-2", "persona.trait", {
        {"metadata", {{"lookup_key", "preferred_style"}, {"topic_id", "T-1"},
                       {"tags", {"writing", "concise"}}, {"priority", 40}}},
        {"llm_content", {{"label", "Style"}, {"text", "Keep answers concise."}}}});
    auto identity = make_record(schema, "P-1", "persona.identity", {
        {"metadata", {{"topic_id", "T-1"}, {"priority", 90}, {"tags", {"identity"}}}},
        {"llm_content", {{"name", "Assistant"}, {"role", "Local"},
                          {"text", "Be precise."}, {"principles", {"Cite evidence"}}}}});
    require(cache.upsert(trait, schema).ok(), "trait upsert failed");
    require(cache.upsert(identity, schema).ok(), "identity upsert failed");
    require(cache.get("P-1").has_value() && cache.contains("P-2"), "by_id lookup failed");
    const auto listed = cache.list_sector("persona");
    require(listed.size() == 2 && listed.front().record.system.memory_id == "P-1",
            "sector index priority order failed");
    const auto keyed = cache.get_by_key("preferred_style", "persona", "T-1");
    require(keyed && keyed->record.system.memory_id == "P-2", "lookup-key index failed");
    SectorFilter filter;
    filter.topic_id = "T-1";
    filter.required_tags = {"writing", "concise"};
    require(cache.list_sector("persona", filter).size() == 1, "sector tag/topic filter failed");
    trait.llm_content["text"] = "A revised preference.";
    require(cache.upsert(trait, schema).ok(), "upsert update failed");
    require(cache.stats().entry_count == 2, "update duplicated entry");
    require(cache.remove("P-2"), "remove failed");
    require(!cache.get_by_key("preferred_style", "persona", "T-1"), "removed lookup key remained indexed");
}

void test_trigger_index_policy_order_and_filters() {
    auto schema = make_schema();
    PinnedSectorCache cache;
    auto block = make_record(schema, "I-1", "instruction.policy", {
        {"metadata", {{"trigger_keys", {"action:fs_write", "mode:strict"}}, {"tags", {"safety"}}, {"priority", 90}}},
        {"llm_content", {{"title", "No write"}, {"text", "Do not write without approval."}}}});
    auto inform = make_record(schema, "I-2", "instruction.workflow", {
        {"metadata", {{"trigger_keys", {"action:fs_write"}}, {"tags", {"repo"}}, {"priority", 20}}},
        {"llm_content", {{"title", "Workflow"}, {"text", "Inspect the target first."}}}});
    require(cache.upsert(block, schema).ok() && cache.upsert(inform, schema).ok(), "trigger entries upsert failed");
    auto hit = cache.match_triggers({"action:fs_write", "mode:strict", "action:fs_write"});
    require(hit.blocked && hit.all_matches.size() == 2 && hit.blocking_entries.size() == 1,
            "trigger postings must deduplicate and detect block");
    TriggerFilter filter;
    filter.sectors = {"instruction"};
    filter.context_tags = {"repo"};
    const auto filtered = cache.match_triggers({"action:fs_write"}, filter);
    require(!filtered.blocked && filtered.all_matches.size() == 1 &&
            filtered.all_matches.front().record.system.memory_id == "I-2",
            "trigger sector/context filter failed");
}

void test_budgets_reject_and_degrade_and_context_compaction() {
    auto schema = make_schema();
    auto large = make_record(schema, "I-9", "instruction.system", {
        {"llm_content", {{"title", "Large"}, {"text", std::string(4096, 'x')}}}});
    PinnedSectorCache strict({512, PinnedOverflowPolicy::Reject});
    const auto rejected = strict.upsert(large, schema);
    require(!rejected.ok() && rejected.status == MemoriaStatus::ErrorPinnedBudgetExceeded,
            "global budget reject policy failed");
    require(strict.stats().entry_count == 0, "rejected entry was cached");
    auto sector_record=make_record(schema,"P-8","persona.identity",{
        {"llm_content",{{"name","Assistant"},{"role","Local"},{"text","Be concise."}}}});
    PinnedSectorCache sector_limited({4096, PinnedOverflowPolicy::Reject});
    sector_limited.set_sector_budget("persona", 256);
    const auto sector_rejected=sector_limited.upsert(sector_record,schema);
    require(!sector_rejected.ok()&&sector_rejected.status==MemoriaStatus::ErrorPinnedBudgetExceeded,
            "per-sector RAM budget was not enforced");

    PinnedSectorCache soft({2048, PinnedOverflowPolicy::DegradeToDisk});
    auto small = make_record(schema, "I-9", "instruction.system", {
        {"llm_content", {{"title", "Small"}, {"text", "short"}}}});
    require(soft.upsert(small,schema).ok()&&soft.contains("I-9"),"initial degrade-cache insert failed");
    large.system.memory_id="I-9";
    const auto degraded = soft.upsert(large, schema);
    require(degraded.ok() && !degraded.value && !soft.contains("I-9"),
            "degrade-to-disk update retained stale cached version");

    PinnedSectorCache cache;
    auto persona = make_record(schema, "P-10", "persona.identity", {
        {"llm_content", {{"name", "Assistant"}, {"role", "Local"},
                          {"text", "Be precise and concise."},
                          {"principles", {"Cite evidence", "Admit uncertainty"}}}}});
    auto instruction = make_record(schema, "I-10", "instruction.system", {
        {"llm_content", {{"title", "Grounding"}, {"text", "Do not invent facts."}}}});
    auto matched_rule=make_record(schema,"I-11","instruction.policy",{
        {"metadata",{{"trigger_keys",{"mode:context"}},{"priority",95}}},
        {"llm_content",{{"title","Context rule"},{"text","Use the active context."}}}});
    require(cache.upsert(persona, schema).ok() && cache.upsert(instruction, schema).ok() &&
            cache.upsert(matched_rule,schema).ok(), "context upsert failed");
    PinnedContextRequest request;
    request.trigger_keys={"mode:context"};
    request.preferred_mode = RenderMode::Full;
    request.max_tokens = 256;
    const auto full = cache.assemble_pinned_context(request);
    require(full.total_tokens <= request.max_tokens && full.sections.size() == 2 &&
            full.sections[1].memory_ids.size() == 2,
            "full context did not include Always and matched-trigger entries");
    require(full.assembled_text.find("Context rule") != std::string::npos, "trigger-matched context entry was omitted");
    request.max_tokens = 35;
    const auto compact = cache.assemble_pinned_context(request);
    require(compact.total_tokens <= request.max_tokens &&
            compact.assembled_text.find("Cite evidence") == std::string::npos,
            "full-to-compact degradation/token budget failed");
}
} // namespace

int main() {
    try {
        test_indexes_update_and_filter();
        test_trigger_index_policy_order_and_filters();
        test_budgets_reject_and_degrade_and_context_compaction();
        std::cout << "[PASS] pinned cache indexes, triggers, budgets, and context assembly\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << '\n';
        return 1;
    }
}
