#include "cognitive/store/cognitive_store.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::cognitive;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

void test_store_crud_transaction_and_outbox() {
    CognitiveStore store;
    std::string err;
    require(store.open(":memory:", err), "open in-memory store: " + err);

    const bool rolled_back = store.transaction([&] {
        GoalTask g;
        g.title = "Harus rollback";
        require(store.create_goal(g) > 0, "create inside tx");
        return false;
    });
    require(!rolled_back && store.list_goals(false).empty(), "rollback mengosongkan goal");

    GoalTask g;
    g.title = "Periksa build";
    g.required_capability = "coder";
    const int64_t gid = store.create_goal(g);
    require(gid > 0, "create_goal berhasil");

    TaskHandoff h;
    h.goal_id = gid;
    h.from_agent = "planner";
    h.to_capability = "coder";
    h.objective = "Periksa build";
    require(store.create_handoff(h) > 0 && store.get_handoff_for_goal(gid).has_value(),
            "handoff tersimpan");

    require(store.append_step({0, gid, 1, "TOOL", "fs_read", "CMakeLists.txt", "ok", true, 100}) > 0,
            "append_step berhasil");
    require(store.list_steps(gid).size() == 1, "list_steps = 1");

    AgendaIntention it;
    it.session_id = "s1";
    it.kind = IntentionKind::AdvanceGoal;
    it.linked_goal_id = gid;
    it.cue_text = g.title;
    require(store.create_intention(it) > 0, "create_intention berhasil");
    require(store.select_work("s1", gid) && store.referenced_work("s1") == gid,
            "select_work & referenced_work sinkron");

    require(store.record_experience({0, "Periksa build CMake", "T-CMAKE", 2, 0, true, 50, "ok", 100}) > 0,
            "record_experience berhasil");
    require(!store.find_similar_experiences("build CMake", "T-CMAKE", 5).empty(),
            "find_similar_experiences menemukan kecocokan");

    require(store.push_outbox({0, "s1", "goal_update", gid, "Selesai", {}, false, 200}) > 0,
            "push_outbox berhasil");
    require(store.undelivered_outbox_count("s1") == 1, "outbox count = 1");
    auto popped = store.pop_undelivered_outbox("s1", 10);
    require(popped.size() == 1 && store.undelivered_outbox_count("s1") == 0,
            "pop_undelivered_outbox menandai delivered");
}

void test_three_tier_goal_fields_and_turn_task_isolation() {
    CognitiveStore store;
    std::string err;
    require(store.open(":memory:", err), "open tier store: " + err);
    GoalTask user_goal;
    user_goal.title = "Laporan user";
    user_goal.role = GoalRole::ReasoningPlan;
    user_goal.return_target = ReturnTarget::Tier1;
    user_goal.work_visibility = WorkVisibility::UserWork;
    user_goal.depends_on = {4, 7};
    const auto user_id = store.create_goal(user_goal);
    require(user_id > 0, "create user goal");
    AgendaIntention intent;
    intent.session_id = "tier-session";
    intent.kind = IntentionKind::AdvanceGoal;
    intent.linked_goal_id = user_id;
    intent.cue_text = user_goal.title;
    require(store.create_intention(intent) > 0, "create user work intention");

    GoalTask internal;
    internal.title = "Eskalasi turn";
    internal.role = GoalRole::SingleTask;
    internal.return_target = ReturnTarget::Tier2;
    internal.work_visibility = WorkVisibility::TurnTask;
    internal.parent_goal_id = user_id;
    const auto internal_id = store.create_goal(internal);
    require(internal_id > 0, "create internal turn task");
    const auto loaded = store.get_goal(user_id);
    require(loaded && loaded->role == GoalRole::ReasoningPlan &&
            loaded->return_target == ReturnTarget::Tier1 &&
            loaded->work_visibility == WorkVisibility::UserWork && loaded->depends_on.size() == 2,
            "round trip typed goal fields");
    require(store.get_goal(internal_id)->role == GoalRole::SingleTask, "round trip task role");
    require(store.list_goals(false, -1, true).size() == 1, "user visibility filter");
    require(store.session_work_roots("tier-session").size() == 1, "internal task excluded from work roots");
    require(store.select_work("tier-session", internal_id) && store.referenced_work("tier-session") == user_id,
            "selecting internal child resolves to user-visible root");
    user_goal.goal_id = user_id;
    user_goal.work_visibility = WorkVisibility::TurnTask;
    require(store.update_goal(user_goal), "update role fields");
    require(store.get_goal(user_id)->work_visibility == WorkVisibility::TurnTask, "persist updated visibility");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"CognitiveStore SQLite CRUD, rollback transaksi, session work, & outbox",
         test_store_crud_transaction_and_outbox},
        {"Three-tier goal fields and turn-task isolation", test_three_tier_goal_fields_and_turn_task_isolation},
        {"AtomicIntent and ExecutionObservation persistence", [] {
            const std::string path = "/home/edelweiss/.hermes/cache/scratch/cognitive_atomic_intents_test.sqlite";
            std::remove(path.c_str());
            std::string error;
            int64_t goal_id = 0;
            int64_t atomic_id = 0;
            {
                CognitiveStore store;
                require(store.open(path, error), "open atomic store: " + error);
                GoalTask goal;
                goal.title = "atomic goal";
                goal_id = store.create_goal(goal);
                require(goal_id > 0, "create atomic test goal");
                AtomicIntent intent;
                intent.goal_id = goal_id;
                intent.intention_id = 91;
                intent.action = "fs_write";
                intent.arguments_raw = "file.txt | contents";
                intent.arguments_json = {{"path", "file.txt"}};
                intent.memory_refs = {"M-RULE"};
                intent.preconditions = {"mandatory_compliant", "tool_allowed", "workspace_available"};
                intent.expected_outcome = "file saved";
                atomic_id = store.create_atomic_intent(intent);
                require(atomic_id > 0, "create atomic intent");
                intent.atomic_intent_id = atomic_id;
                intent.status = AtomicIntentStatus::Executing;
                require(store.update_atomic_intent(intent), "update atomic intent state");
                ExecutionObservation observation;
                observation.atomic_intent_id = atomic_id;
                observation.goal_id = goal_id;
                observation.action = "fs_write";
                observation.succeeded = true;
                observation.outcome_summary = "saved file.txt";
                observation.memory_refs = {"M-RULE"};
                observation.duration_ms = 12;
                require(store.record_observation(observation) > 0, "record execution observation");
            }
            {
                CognitiveStore store;
                require(store.open(path, error), "reopen atomic store: " + error);
                const auto intents = store.list_atomic_intents(goal_id);
                require(intents.size() == 1 && intents.front().atomic_intent_id == atomic_id &&
                        intents.front().status == AtomicIntentStatus::Executing &&
                        intents.front().action == "fs_write" && intents.front().memory_refs == std::vector<std::string>{"M-RULE"},
                        "atomic intent survives reopen with structured fields");
                const auto observations = store.list_observations(goal_id);
                require(observations.size() == 1 && observations.front().atomic_intent_id == atomic_id &&
                        observations.front().succeeded && observations.front().duration_ms == 12,
                        "execution observation survives reopen");
            }
            std::remove(path.c_str());
        }},
    };

    int failed = 0;
    for (const auto& [name, fn] : suite) {
        try {
            fn();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << " -> " << e.what() << "\n";
            ++failed;
        }
    }
    return failed == 0 ? 0 : 1;
}
