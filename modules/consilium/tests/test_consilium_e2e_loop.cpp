#include "consilium/consilium.hpp"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium;

int main() {
    try {
        const auto definitions = intentio::parse_pipeline_definitions(R"JSON({
          "schema_version": 1,
          "gates": [{"schema_version": 1, "depth": 0, "lane": 0,
                     "mode": "lexical", "packs": ["basic"]}],
          "packs": [{"schema_version": 1, "pack_id": "basic",
                     "emit_rules": [{"name": "answer", "kind": "reply",
                       "summary": "Respond to greeting",
                       "when": {"conditions": [{"source": "intent", "key": "hello",
                                                  "op": "active"}]}}]}],
          "records": [{"key": "hello", "pack_id": "basic",
                       "patterns": ["hello", "hi"]}]
        })JSON");
        auto pipeline = std::make_shared<intentio::IntentPipeline>(definitions);
        auto engine = std::make_shared<voluntas::VoluntasEngine>(
            std::make_shared<voluntas::InMemoryAgendaStore>());
        ConsiliumCoordinator coordinator(pipeline, engine);

        TurnInput turn;
        turn.session_id = "e2e-session";
        turn.correlation_id = "e2e-turn-1";
        turn.now_ms = 100;
        turn.query.text = "hi";
        const auto outcome = coordinator.process_turn(turn);
        if (!outcome.dispatch_errors.empty() || outcome.dispatched_intentions.size() != 1)
            throw std::runtime_error("emitted reply was not dispatched cleanly");
        if (outcome.intentio_result.intent.active_count != 1)
            throw std::runtime_error("intent recognition did not report one active intent");

        const auto selected = engine->select_next(101, turn.session_id);
        if (!selected.has_selection || selected.item.external_emitted_id !=
                outcome.dispatched_intentions.front().emitted_id)
            throw std::runtime_error("dispatched agenda item was not schedulable");
        if (!engine->set_status(selected.item.id, voluntas::IntentionStatus::Completed, 102))
            throw std::runtime_error("agenda item completion failed");
        if (engine->select_next(103, turn.session_id).has_selection)
            throw std::runtime_error("completed agenda item remained schedulable");

        std::cout << "[PASS] intentio -> coordinator -> voluntas -> completion\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] Consilium E2E loop: " << error.what() << '\n';
        return 1;
    }
}
