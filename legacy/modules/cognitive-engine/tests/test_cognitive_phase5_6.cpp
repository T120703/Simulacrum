#include "cognitive/runtime/cognitive_core.hpp"
#include "cognitive/runtime/experience_processor.hpp"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::cognitive;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("PHASE5_6_TEST_FAILED: " + message);
}

class BlockingMemoryBackend final : public IMemoryActivationBackend {
public:
    std::vector<MemoryActivationCandidate> fetch_mandatory(const CompiledRetrievalPlan&) override {
        MemoryActivationCandidate instruction;
        instruction.id = "M-BLOCK-FS-WRITE";
        instruction.content = "Do not write files in this test.";
        instruction.rendered_line = instruction.content;
        instruction.relevance = 1.0;
        instruction.storage_group = "instruction";
        instruction.is_mandatory = true;
        instruction.blocks_action = true;
        instruction.applies_to_actions = {"fs_write"};
        return {instruction};
    }
    std::vector<MemoryActivationCandidate> search_semantic(
            const CompiledRetrievalPlan&, const std::string&) override { return {}; }
    std::vector<MemoryActivationCandidate> traverse_associations(
            const CompiledRetrievalPlan&, const std::vector<std::string>&) override { return {}; }
    std::vector<MemoryActivationCandidate> fetch_by_ids(
            const std::vector<std::string>&) override { return {}; }
};

void test_atomic_intent_mandatory_block() {
    CognitiveCore core;
    CognitiveCoreConfig config;
    config.db_path = ":memory:";
    config.default_workspace_root = "/home/edelweiss/.hermes/cache/scratch";
    config.tool_policy.allow_workspace_write_auto = true;
    config.memory_activation.enabled = true;
    config.memory_activation.instruction_driven = true;
    config.memory_activation.grounding.mandatory_instruction_loading = true;
    std::string error;
    require(core.open(config, error), "open blocked-tool core: " + error);
    core.set_memory_activation_backend(std::make_shared<BlockingMemoryBackend>());
    core.agents().register_agent({"general", {"general"}, {"fs_write"}, "", ToolRiskTier::WorkspaceWrite, {}});
    int tool_calls = 0;
    core.tools().register_tool({"fs_write", "write fixture", "path | content", ToolRiskTier::WorkspaceWrite, 100,
        [&](const std::string&, const std::string&) -> ToolResult {
            ++tool_calls;
            return {true, "unexpected write", {}};
        }});
    core.set_worker_decide_fn([](const auto&, const auto&, const auto&, const auto&, bool&, std::string&) {
        return std::string("ACTION: TOOL\nTOOL: fs_write\nARGS: file.txt | no\n");
    });
    const auto goal_id = core.create_user_goal("Write a file", "", 0.8f, "T-RAM");
    require(goal_id > 0, "create blocked-tool goal");
    const auto result = core.step_once(1000);
    require(result.executed && tool_calls == 0, "mandatory block prevents handler execution");
    const auto atomic = core.store().list_atomic_intents(goal_id);
    const auto observations = core.store().list_observations(goal_id);
    require(atomic.size() == 1 && atomic.front().status == AtomicIntentStatus::Blocked,
            "blocked AtomicIntent persisted");
    require(observations.size() == 1 && observations.front().error_kind == "mandatory_blocked",
            "mandatory-block ExecutionObservation persisted");
}

void test_success_episode_and_deferred_reflection() {
    CognitiveCore core;
    CognitiveCoreConfig config;
    config.db_path = ":memory:";
    config.default_workspace_root = "/home/edelweiss/.hermes/cache/scratch";
    config.memory_activation.enabled = false;
    std::string error;
    require(core.open(config, error), "open success/reflection core: " + error);
    core.agents().register_agent({"general", {"general"}, {"inspect_mock"}, "", ToolRiskTier::ReadOnly, {}});
    core.tools().register_tool({"inspect_mock", "fixture inspection", "query", ToolRiskTier::ReadOnly, 100,
        [](const std::string& args, const std::string&) -> ToolResult {
            return {true, "observed " + args, {}};
        }});
    int worker_calls = 0;
    core.set_worker_decide_fn([&](const auto&, const auto&, const auto&, const auto&, bool&, std::string&) {
        if (++worker_calls == 1) return std::string("ACTION: TOOL\nTOOL: inspect_mock\nARGS: RAM\n");
        return std::string("ACTION: COMPLETE\nTEXT: Inspection completed with tool evidence.\n");
    });

    ExecutionEpisodeDraft persisted_episode;
    int episode_writes = 0;
    core.set_persist_execution_episode_fn([&](const ExecutionEpisodeDraft& episode) {
        persisted_episode = episode;
        ++episode_writes;
        return std::string("EP-PHASE6-1");
    });
    ReflectedLesson persisted_lesson;
    int lesson_writes = 0;
    core.set_persist_reflected_lesson_fn([&](const ReflectedLesson& lesson) {
        persisted_lesson = lesson;
        ++lesson_writes;
        return std::string("M-PHASE6-1");
    });

    const auto goal_id = core.create_user_goal("Inspect RAM", "Check RAM fixture", 0.8f, "T-RAM");
    require(goal_id > 0, "create success goal");
    require(core.step_once(1100).executed, "execute tool step");
    const auto atomic = core.store().list_atomic_intents(goal_id);
    const auto observations = core.store().list_observations(goal_id);
    require(atomic.size() == 1 && atomic.front().status == AtomicIntentStatus::Succeeded,
            "successful AtomicIntent persisted");
    require(observations.size() == 1 && observations.front().succeeded &&
            observations.front().action == "inspect_mock", "successful tool observation persisted");
    require(core.step_once(1200).executed, "complete goal after tool evidence");
    require(episode_writes == 1 && persisted_episode.succeeded &&
            persisted_episode.topic_id == "T-RAM" && !persisted_episode.events.empty(),
            "terminal goal persisted as evidence-bearing episode");
    const auto intentions = core.store().list_intentions(false);
    const auto reflection = std::find_if(intentions.begin(), intentions.end(), [](const auto& item) {
        return item.kind == IntentionKind::MaintainMemory &&
               item.payload.value("maintenance_kind", std::string{}) == "reflect_experience";
    });
    require(reflection != intentions.end() && reflection->urgency == 0.25f,
            "reflection was scheduled as low-priority maintenance");
    require(core.step_once(1300).executed, "run deferred reflection");
    require(lesson_writes == 1 && persisted_lesson.epistemic == "hypothesis" &&
            persisted_lesson.template_id == "atomic.state", "first success remains a hypothesis");
}

void test_epistemic_hierarchy() {
    ExecutionEpisodeDraft failure;
    failure.goal_id = 9;
    failure.topic_id = "T-RAM";
    failure.title = "failed RAM inspection";
    failure.summary = "Tool execution failed.";
    failure.succeeded = false;
    failure.events = {"TOOL fs_read -> FAIL(tool_error)"};
    failure.failed_actions = {"fs_read"};
    auto failed_lessons = ExperienceProcessor::reflect_deterministic(failure, {}, "EP-FAIL");
    require(failed_lessons.size() == 1 && failed_lessons.front().epistemic == "hypothesis" &&
            failed_lessons.front().is_failure_lesson, "failure never becomes an observation");

    ExecutionEpisodeDraft success;
    success.goal_id = 10;
    success.topic_id = "T-RAM";
    success.title = "successful RAM inspection";
    success.summary = "RAM inspection completed.";
    success.succeeded = true;
    success.events = {"TOOL fs_read -> OK: observed RAM"};
    TaskExperience prior;
    prior.goal_title = success.title;
    prior.topic_id = success.topic_id;
    prior.succeeded = true;
    auto repeated_lessons = ExperienceProcessor::reflect_deterministic(success, {prior}, "EP-REPEAT");
    require(repeated_lessons.size() == 1 && repeated_lessons.front().template_id == "atomic.procedure" &&
            repeated_lessons.front().epistemic == "observation", "repeated tool-backed success is promoted");
    require(repeated_lessons.front().epistemic != "user_fact", "reflection never manufactures user_fact");
}

void test_topic_scoped_knowledge_gap_wakeup() {
    CognitiveCore core;
    CognitiveCoreConfig config;
    config.db_path = ":memory:";
    config.memory_activation.enabled = false;
    std::string error;
    require(core.open(config, error), "open wakeup core: " + error);

    auto add_blocked_goal = [&](const std::string& title, const std::string& topic, const std::string& reason) {
        GoalTask goal;
        goal.title = title;
        goal.topic_id = topic;
        goal.status = GoalStatus::Blocked;
        goal.metadata["blocked_reason"] = reason;
        goal.created_at_ms = goal.updated_at_ms = 100;
        const auto id = core.store().create_goal(goal);
        require(id > 0, "persist blocked goal");
        AgendaIntention intention;
        intention.kind = IntentionKind::AdvanceGoal;
        intention.linked_goal_id = id;
        intention.cue_text = title;
        intention.created_at_ms = intention.updated_at_ms = 100;
        require(core.store().create_intention(intention) > 0, "persist blocked goal intention");
        return id;
    };

    const auto ram_gap = add_blocked_goal("RAM gap", "T-RAM", "knowledge_gap");
    const auto other_gap = add_blocked_goal("Other gap", "T-OTHER", "knowledge_gap");
    const auto anti_loop = add_blocked_goal("Loop", "T-RAM", "anti_loop_guard");
    core.notify_memory_event("M-NEW", "KnowledgeGapResolved", "T-RAM");
    require(core.store().get_goal(ram_gap)->status == GoalStatus::InProgress,
            "matching topic knowledge gap wakes");
    require(core.store().get_goal(other_gap)->status == GoalStatus::Blocked &&
            core.store().get_goal(anti_loop)->status == GoalStatus::Blocked,
            "other topic and non-knowledge block reasons stay blocked");
    const auto active_intentions = core.store().list_intentions(true);
    const auto ram_wake_count = std::count_if(active_intentions.begin(), active_intentions.end(), [&](const auto& item) {
        return item.linked_goal_id == ram_gap && item.kind == IntentionKind::AdvanceGoal;
    });
    require(ram_wake_count == 1, "wakeup reuses existing intention instead of creating activation duplicates");
}

} // namespace

int main() {
    test_atomic_intent_mandatory_block();
    test_success_episode_and_deferred_reflection();
    test_epistemic_hierarchy();
    test_topic_scoped_knowledge_gap_wakeup();
    return 0;
}
