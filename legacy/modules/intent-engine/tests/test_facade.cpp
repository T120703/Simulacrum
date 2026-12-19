#include "intent-engine/intent_engine.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

static void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

int main() {
    using namespace simulacrum::intent_engine;

    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 5,
      "phase_1_classify": {
        "defaults": { "threshold": 0.5 },
        "calibration": { "centering": false },
        "intents": [{ "key": "high_ctx", "examples": ["ringkas konteks"] }]
      },
      "phase_4_enrich": {
        "by_intent": { "high_ctx": { "hint.brevity": "true" } }
      }
    })JSON"));
    IntentRecognizer recognizer(nullptr, defs);

    IntentQuery q;
    q.state.set("usage", 90);
    q.state.set("hint.brevity", true);
    auto r = recognizer.process(q);

#if INTENT_ENGINE_HAS_PROMPT_INJECTOR
    InstructionInjector inj;
    inj.register_alias("short_note", "Context padat, jawab ringkas.");
    inj.register_template_rule(
        "brevity",
        [](const SystemState& s) { return s.get_bool("hint.brevity"); },
        "{short_note}");
    require(inj.inject("Halo", r.state).find("Context padat") != std::string::npos,
            "prompt-injector via facade");
#endif

#if INTENT_ENGINE_HAS_ACTION_EXECUTOR
    ActionExecutor exec;
    exec.register_function("ping", [](const FunctionCallContext&) {
        return FunctionCallOutput{true, 0, "pong", "", {}};
    });
    ActionDefinition adef;
    adef.name = "do_ping";
    adef.kind = ActionKind::Function;
    adef.target = "ping";
    adef.output_state_key = "ping.out";
    adef.condition = [](const SystemState& s) { return s.get_bool("hint.brevity"); };
    exec.register_action(adef);
    auto batch = exec.execute(r.state);
    require(batch.state.get_string("ping.out") == "pong", "action-executor via facade");
#endif

#if INTENT_ENGINE_HAS_PIPELINE
    IntentPipeline pipe(nullptr, defs);
    pipe.injector().register_alias("tag", "RINGKAS");
    pipe.injector().register_template_rule(
        "b", [](const SystemState& s) { return s.get_bool("hint.brevity"); }, "{tag}");
    auto pres = pipe.process(q);
    require(pres.final_prompt.find("RINGKAS") != std::string::npos, "intent-pipeline via facade");
#endif

    std::cout << "[PASS] intent-engine facade test\n";
    return 0;
}
