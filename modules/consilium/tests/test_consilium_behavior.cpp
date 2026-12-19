#include "consilium/consilium.hpp"
#include <nlohmann/json.hpp>
#include <functional>
#include <future>
#include <set>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::consilium;
namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::shared_ptr<intentio::IntentPipeline> pipeline(const std::string& rules) {
    const std::string config = R"({"schema_version":1,"gates":[{"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["p"]}],"packs":[{"schema_version":1,"pack_id":"p","emit_rules":)" + rules + R"(}],"records":[{"key":"hi","pack_id":"p","patterns":["hi"]}]})";
    return std::make_shared<intentio::IntentPipeline>(intentio::parse_pipeline_definitions(config));
}
TurnInput turn(const std::string& session = "s") {
    TurnInput input; input.session_id = session; input.correlation_id = "correlation";
    input.now_ms = 101; input.query.text = "hi"; return input;
}
void test_parent_and_dependency_registration() {
    auto pipe = pipeline(R"([{"name":"root","kind":"goal","summary":"root","urgency":0.9,"target":"search","params":{"q":"hello"},"metadata":{"source":"test"}}, {"name":"child","kind":"action","summary":"child","parent_rule":"root","depends_on_rules":["root"],"topic_id":"topic","importance":0.8}])");
    auto engine = std::make_shared<voluntas::VoluntasEngine>(std::make_shared<voluntas::InMemoryAgendaStore>());
    ConsiliumCoordinator coordinator(pipe, engine);
    const auto result = coordinator.process_turn(turn());
    check(result.dispatch_errors.empty(), "no dispatch errors");
    check(result.dispatched_intentions.size() == 2, "both emissions registered");
    const auto root = engine->get(result.dispatched_intentions[0].voluntas_id);
    const auto child = engine->get(result.dispatched_intentions[1].voluntas_id);
    check(root && child && child->parent_id == root->id, "emitted parent translated");
    check(child->depends_on == std::vector<voluntas::IntentionId>{root->id}, "dependency translated");
    check(root->sequence_order < child->sequence_order, "sequence preserved");
    check(child->topic_id == "topic" && child->importance == 0.8f, "metadata retained");
    check(root->external_emitted_id == result.dispatched_intentions[0].emitted_id, "emission identity retained");
    const auto payload = nlohmann::json::parse(root->payload);
    check(payload.at("target") == "search" && payload.at("params").at("q") == "hello" &&
          payload.at("metadata").at("source") == "test", "structured payload retained");
    check(child->payload.empty(), "empty payload when no target, params, metadata");
}
void test_external_parent_precedence_and_session_boundary() {
    auto pipe = pipeline(R"([{"name":"child","kind":"goal","target_ref":"{state.parent}","summary":"child"}])");
    auto engine = std::make_shared<voluntas::VoluntasEngine>(std::make_shared<voluntas::InMemoryAgendaStore>());
    voluntas::AgendaItem mine; mine.session_id = "s";
    voluntas::AgendaItem other; other.session_id = "other";
    auto mine_id = engine->add(mine), other_id = engine->add(other);
    ConsiliumCoordinator coordinator(pipe, engine);
    auto input = turn(); input.parent_id = other_id;
    input.query.state.set("parent", std::to_string(mine_id));
    auto ok = coordinator.process_turn(input);
    check(ok.dispatch_errors.empty() && ok.dispatched_intentions.size() == 1, "target_ref wins over input parent");
    check(engine->get(ok.dispatched_intentions[0].voluntas_id)->parent_id == mine_id, "target_ref linked");
    input.query.state.set("parent", std::to_string(other_id));
    auto rejected = coordinator.process_turn(input);
    check(rejected.dispatched_intentions.empty() && rejected.dispatch_errors.size() == 1, "cross-session parent rejected explicitly");
}
void test_unresolved_parent_is_not_dropped() {
    auto pipe = pipeline(R"([{"name":"child","kind":"action","target_ref":"missing"}])");
    ConsiliumCoordinator coordinator(pipe);
    auto outcome = coordinator.process_turn(turn());
    check(outcome.dispatched_intentions.empty() && outcome.dispatch_errors.size() == 1, "unresolved ref reported");
    check(outcome.dispatch_errors[0].reason.find("parent") != std::string::npos, "parent error reason");
}
void sqlite_lifecycle() {
    voluntas::SqliteAgendaStore db;
    auto reopen=[&]{
        for(int i=0;i<20;++i){
            check(db.open(":memory:"),"reopen SQLite");
            db.list({});
            db.close();
        }
    };
    auto a=std::async(std::launch::async,reopen);
    auto b=std::async(std::launch::async,reopen);
    for(int i=0;i<100;++i){
        db.is_open();
        db.get(1);
        db.list({});
    }
    a.get();
    b.get();
    check(db.open(":memory:")&&db.create({})>0,"SQLite unusable after concurrent reopen");
}

void shared_engine() {
    auto engine=std::make_shared<voluntas::VoluntasEngine>(std::make_shared<voluntas::InMemoryAgendaStore>());
    auto pipe=pipeline(R"([{"name":"answer","kind":"reply"}])");
    std::vector<std::future<void>> tasks;
    for(int worker=0;worker<4;++worker){
        tasks.push_back(std::async(std::launch::async,[&,worker]{
            ConsiliumCoordinator coordinator(pipe,engine);
            const auto session="session-"+std::to_string(worker);
            for(size_t n=1;n<=32;++n){
                auto outcome=coordinator.process_turn(turn(session));
                check(outcome.dispatch_errors.empty()&&outcome.dispatched_intentions.size()==1,"shared dispatch");
                check(outcome.voluntas_snapshot.open_items_count==n,"session leaked");
            }
        }));
    }
    for(auto& task:tasks)task.get();
    std::set<std::string> ids;
    for(const auto& item:engine->list({}))ids.insert(item.external_emitted_id);
    check(ids.size()==128,"emitted id collision");
    ConsiliumCoordinator coordinator(pipe,engine);
    auto empty=coordinator.process_turn(turn(""));
    check(!empty.dispatch_errors.empty()&&!empty.voluntas_snapshot.open_items_count,"missing session");
}
} // namespace
int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"SQLite lifecycle",sqlite_lifecycle},
        {"shared engine",shared_engine},
        {"parent, dependencies and payload", test_parent_and_dependency_registration},
        {"external parent precedence and session", test_external_parent_precedence_and_session_boundary},
        {"unresolved parent", test_unresolved_parent_is_not_dropped}};
    int failed = 0;
    for (const auto& test : tests) try { test.second(); std::cout << "[PASS] " << test.first << '\n'; }
    catch (const std::exception& e) { ++failed; std::cerr << "[FAIL] " << test.first << ": " << e.what() << '\n'; }
    return failed ? 1 : 0;
}