#include "consilium/consilium.hpp"
#include <iostream>
#include <filesystem>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium;
namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::shared_ptr<intentio::IntentPipeline> pipeline() {
    auto definitions = intentio::parse_pipeline_definitions(R"({"schema_version":1,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["p"]}],"packs":[{"schema_version":1,"pack_id":"p","emit_rules":[{"name":"reply","kind":"reply","summary":"{state.voluntas.open_items_count}","when":{"conditions":[{"source":"intent","key":"hi","op":"active"}]}}]}],"records":[{"key":"hi","pack_id":"p","patterns":["hi"]}]})");
    return std::make_shared<intentio::IntentPipeline>(std::move(definitions));
}
void test_session_projection_and_dispatch() {
    const auto root = std::filesystem::temp_directory_path() / ("p8-agenda-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    {
        auto persistent = ConsiliumCoordinator::persistent(pipeline(),root.string());
        TurnInput request;
        request.query.text="hi";
        check(persistent.process_turn(request).dispatched_intentions.size()==1,"persist agenda");
    }
    check(std::filesystem::is_regular_file(root/"voluntas"/"agenda.sqlite"),"agenda path");
    {
        auto restored = ConsiliumCoordinator::persistent(pipeline(),root.string());
        check(restored.voluntas().snapshot(0,"default").open_items_count==1,"restore agenda");
    }
    std::filesystem::remove_all(root);
    auto engine = std::make_shared<voluntas::VoluntasEngine>(std::make_shared<voluntas::InMemoryAgendaStore>());
    voluntas::AgendaItem existing; existing.session_id = "other"; existing.summary = "private";
    check(engine->add(existing) > 0, "seed other session");
    ConsiliumCoordinator coordinator(pipeline(), engine);
    TurnInput input; input.session_id = "mine"; input.correlation_id = "turn-1";
    input.now_ms = 100; input.query.text = "hi";
    const auto result = coordinator.process_turn(input);
    check(result.intentio_result.ok(), "pipeline result");
    check(result.dispatched_intentions.size() == 1, "reply dispatched");
    const auto item = engine->get(result.dispatched_intentions.front().voluntas_id);
    check(item && item->session_id == "mine", "registration session");
    check(item->summary == "0", "snapshot excludes other session");
    check(item->batch_correlation_id == "turn-1", "correlation retained");
    check(result.voluntas_snapshot.open_items_count == 1, "returned snapshot session isolated");
}
} // namespace
int main() { try { test_session_projection_and_dispatch(); std::cout << "[PASS] facade session projection and dispatch\n"; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; } }