#include "consilium/voluntas.hpp"

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium::voluntas;

int main() {
    auto store = std::make_shared<SqliteAgendaStore>();
    std::string err;
    if (!store->open(":memory:", &err)) {
        throw std::runtime_error("Failed to open in-memory sqlite store: " + err);
    }

    VoluntasEngine engine(store);

    const std::string batch_json = R"JSON({
      "schema_version": 1,
      "items": [
        {
          "ref": "p_goal",
          "kind": "goal",
          "status": "waiting_children",
          "horizon": "persistent",
          "session_id": "session-a",
          "topic_id": "T-GOAL",
          "summary": "cross-session goal",
          "importance": 0.9
        },
        {
          "ref": "p_step",
          "parent_ref": "p_goal",
          "kind": "action",
          "status": "active",
          "horizon": "persistent",
          "session_id": "session-a",
          "topic_id": "T-GOAL",
          "summary": "isolated persistent step",
          "importance": 0.9,
          "payload": { "target": "inspect", "params": { "file": "main.cpp" } }
        },
        {
          "ref": "s_step",
          "kind": "action",
          "status": "pending",
          "horizon": "session",
          "session_id": "session-a",
          "topic_id": "T-SESSION",
          "summary": "session-only step",
          "urgency": 0.8
        }
      ]
    })JSON";

    std::vector<AgendaBatchEntry> parsed;
    if (!parse_agenda_batch_json(batch_json, parsed, &err)) {
        throw std::runtime_error("Voluntas JSON parse failed: " + err);
    }
    const auto ids = engine.add_batch(parsed);
    if (ids.size() != 3 || ids[0] <= 0 || ids[1] <= 0 || ids[2] <= 0) {
        throw std::runtime_error("Voluntas JSON batch creation failed");
    }
    const auto persistent_step_id = ids[1];

    UrgencyProfile base;
    base.weights.importance_weight = 0.5f;
    base.noise.amplitude = 0.05f;
    base.noise.seed = 11;
    base.noise.window_ms = 1000;
    engine.set_base_urgency_profile(base);

    UrgencyOverlay emotion;
    emotion.topic_bias_delta["T-GOAL"] = 0.2f;
    engine.set_urgency_overlay("emotion", emotion);

    const auto effective = engine.effective_urgency_profile();
    if (std::abs(effective.weights.urgency_weight - 1.0f) > 1e-5f ||
        std::abs(effective.weights.importance_weight - 0.5f) > 1e-5f ||
        std::abs(effective.topic_bias.at("T-GOAL") - 0.2f) > 1e-5f) {
        throw std::runtime_error("Voluntas base + overlay urgency merge failed");
    }

    const auto selected = engine.select_next(100, "session-b");
    const auto snap_b = engine.snapshot(100, "session-b");
    if (!selected.has_selection || selected.item.id != persistent_step_id ||
        selected.item.payload.find("inspect") == std::string::npos ||
        !snap_b.has_active_item || snap_b.active_item_id != persistent_step_id) {
        throw std::runtime_error("Voluntas persistent cross-session isolation failed");
    }

    std::cout << "[PASS] consilium_voluntas_isolation_tests\n";
    return 0;
}
