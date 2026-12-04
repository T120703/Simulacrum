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

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"CognitiveStore SQLite CRUD, rollback transaksi, session work, & outbox",
         test_store_crud_transaction_and_outbox},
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
