#include "intent-pipeline/intent_pipeline.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::intent;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

class SimpleMockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int dimension() const override { return 3; }
    std::string identity_fingerprint() const override { return "pipe-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (t.find("debug") != std::string::npos || t.find("bug") != std::string::npos ||
            t.find("main.cpp") != std::string::npos) return {1.0f, 0.0f, 0.0f};
        if (t.find("halo") != std::string::npos) return {0.0f, 1.0f, 0.0f};
        return {0.0f, 0.0f, 1.0f};
    }
private:
    bool ready_ = false;
};

const char* kFullV5Json = R"JSON({
  "version": 5,
  "phase_1_classify": {
    "defaults": { "threshold": 0.5, "top_k": 3 },
    "calibration": { "centering": false },
    "intents": [
      { "key": "domain.code", "role": "domain", "examples": ["debug bug di main.cpp"] },
      { "key": "action.greet", "role": "action", "examples": ["halo"] }
    ]
  },
  "phase_4_enrich": {
    "emit_diagnostics": true,
    "by_intent": { "domain.code": { "procedure": "debug_protocol" } }
  },
  "phase_5_actions": {
    "enabled": true,
    "default_function_policy": "auto",
    "default_program_policy": "confirm",
    "allow_external_programs": true,
    "allowed_programs": ["echo"],
    "actions": [{
      "name": "auto_analyzer", "kind": "function", "target": "analyze_bug",
      "args": ["{target_file}"], "policy": "auto", "priority": 100,
      "output_state_key": "tool.analysis", "description": "Analisis cepat in-process",
      "conditions": [{ "source": "intent", "key": "domain.code", "op": "active", "min_score": 0.6 }]
    }, {
      "name": "confirm_echo", "kind": "program", "target": "echo",
      "args": ["DIAG:{target_file}"], "policy": "confirm", "priority": 50,
      "output_state_key": "tool.diag", "description": "Cetak diagnostik via program eksternal",
      "conditions": [{ "source": "intent", "key": "domain.code", "op": "active" }]
    }]
  },
  "phase_6_inject": {
    "enabled": true,
    "position": "prefix",
    "max_instruction_chars": 0,
    "aliases": {
      "target_file": { "state_key": "code.file", "default": "main.cpp" },
      "analysis_out": { "state_key": "tool.analysis", "default": "(belum tersedia)" },
      "diag_out": { "state_key": "tool.diag", "default": "(menunggu konfirmasi)" },
      "long_debug_protocol": ["=== PROTOKOL DEBUGGING PANJANG ===", "1. File target: {target_file}", "2. Analisis otomatis: {analysis_out}", "3. Diagnostik eksternal: {diag_out}", "4. Jangan ubah API publik kecuali diminta."]
    },
    "rules": [{
      "name": "inject_debug", "priority": 100, "open_tag": "[DEBUG_CTX]", "close_tag": "[/DEBUG_CTX]",
      "template": "{long_debug_protocol}",
      "conditions": [{ "source": "intent", "key": "domain.code", "op": "active" }]
    }]
  }
})JSON";

void test_full_v5_pipeline_auto_confirm_and_reinject() {
    auto pdefs = parse_pipeline_definitions(kFullV5Json);
    auto adapter = std::make_shared<SimpleMockAdapter>();
    adapter->initialize("");

    IntentPipeline pipe(adapter, std::move(pdefs));
    require(pipe.build_prototypes(), "build prototypes");
    pipe.executor().register_function("analyze_bug", [](const FunctionCallContext& ctx) {
        FunctionCallOutput out;
        out.output = "null-ptr suspect di " + (ctx.args.empty() ? "?" : ctx.args[0]);
        return out;
    });

    IntentQuery q;
    q.text = "Tolong debug bug di main.cpp";
    q.state.set("code.file", "engine.cpp");
    auto res = pipe.process(q);

    require(res.ok(), "pipeline ok");
    require(res.intent.primary_intent == "domain.code", "intent domain.code aktif");
    require(res.state.get_string("tool.analysis") == "null-ptr suspect di engine.cpp", "fungsi auto & state");
    require(res.has_pending_actions() && res.execution.pending.size() == 1, "program ditahan");
    require(res.final_prompt.find("Analisis otomatis: null-ptr suspect di engine.cpp") != std::string::npos, "prompt awal berisi analisis");

#ifndef _WIN32
    auto confirmed = pipe.confirm_action(res.execution.pending[0].request_id, res);
    require(confirmed.ok(), "confirm_action berhasil: " + confirmed.error_message);
    require(!res.has_pending_actions(), "pending kosong setelah confirm");
    require(res.state.get_string("tool.diag") == "DIAG:engine.cpp", "output program masuk state");
    require(res.final_prompt.find("Diagnostik eksternal: DIAG:engine.cpp") != std::string::npos, "prompt ter-update");
#endif
}

void test_pipeline_reject_action() {
    auto pdefs = parse_pipeline_definitions(kFullV5Json);
    auto adapter = std::make_shared<SimpleMockAdapter>();
    adapter->initialize("");
    IntentPipeline pipe(adapter, std::move(pdefs));
    require(pipe.build_prototypes(), "build");
    pipe.executor().register_function("analyze_bug", [](const FunctionCallContext&) {
        return FunctionCallOutput{true, 0, "ok", "", {}};
    });

    IntentQuery q;
    q.text = "debug main.cpp";
    auto res = pipe.process(q);
    require(res.has_pending_actions(), "ada pending");
    auto rejected = pipe.reject_action(res.execution.pending[0].request_id, res, "tidak perlu");
    require(rejected.status == ActionStatus::Rejected, "status Rejected");
    require(!res.has_pending_actions(), "pending kosong setelah reject");
    require(res.state.get_string("exec.confirm_echo.status") == "rejected", "status rejected tercatat");
}

void test_manual_wiring_bridge_with_intent_definition_only() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 5,
      "phase_1_classify": {
        "defaults": { "threshold": 0.5 }, "calibration": { "centering": false },
        "intents": [{ "key": "domain.code", "examples": ["debug bug"] }]
      }
    })JSON"));
    auto adapter = std::make_shared<SimpleMockAdapter>();
    adapter->initialize("");
    IntentPipeline pipe(adapter, defs);
    require(pipe.build_prototypes(), "build");

    pipe.aliases().register_state_alias("target_file", "code.file", "unknown.cpp");
    pipe.aliases().register_state_alias("lint_summary", "tool.lint.output", "(belum ada)");
    pipe.aliases().register_alias("debug_context_block",
        "=== HASIL ANALISIS ===\nFile: {target_file}\nTemuan: {lint_summary}\nStatus: {state.lint.severity|normal}");

    pipe.executor().register_function("run_lint", [](const FunctionCallContext& ctx) {
        FunctionCallOutput out;
        out.output = "0 error pada " + (ctx.args.empty() ? "?" : ctx.args[0]);
        out.state_updates["lint.severity"] = "clean";
        return out;
    });

    ActionDefinition adef;
    adef.name = "lint_check";
    adef.kind = ActionKind::Function;
    adef.target = "run_lint";
    adef.args = {"{target_file}"};
    adef.policy = ExecutionPolicy::Auto;
    adef.output_state_key = "tool.lint.output";
    adef.condition = [](const SystemState& s) { return s.get_bool("intent.has.domain.code"); };
    pipe.executor().register_action(adef);

    InjectionConfig icfg = pipe.injector().config();
    icfg.max_instruction_chars = 0;
    pipe.injector().set_config(icfg);
    pipe.injector().register_template_rule("inject_lint",
        [](const SystemState& st) { return st.has("tool.lint.output"); },
        "{debug_context_block}", 100, "prefix", "[TOOL]", "");

    IntentQuery q;
    q.text = "debug main.cpp";
    q.state.set("code.file", "main.cpp");
    auto res = pipe.process(q);
    require(res.final_prompt.find("File: main.cpp") != std::string::npos, "alias target_file");
    require(res.final_prompt.find("Temuan: 0 error pada main.cpp") != std::string::npos, "hasil fungsi");
    require(res.final_prompt.find("Status: clean") != std::string::npos, "state_updates");
}

void test_v5_validation_for_phase5_and_phase6() {
    auto throws = [](const char* j) {
        try { parse_pipeline_definitions(j); return false; }
        catch (const std::exception&) { return true; }
    };

    require(throws(R"JSON({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_5_actions":{"actions":[{"name":"bad_ref","kind":"function","target":"fn","conditions":[{"source":"intent","key":"hantu","op":"active"}]}]}})JSON"), "phase5 intent ref");
    require(throws(R"JSON({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_5_actions":{"default_program_policy":"inherit"}})JSON"), "phase5 policy");
    require(throws(R"JSON({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_6_inject":{"aliases":{"state.bad":"tidak boleh"}}})JSON"), "phase6 alias");
    require(throws(R"JSON({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_6_inject":{"rules":[{"name":"r1","template":"hi","conditions":[{"source":"intent","key":"tidak_ada","op":"active"}]}]}})JSON"), "phase6 intent ref");
    require(throws(R"JSON({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_7_unknown":{}})JSON"), "field root");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"full JSON v5 pipeline (Auto + Confirm + Re-inject)", test_full_v5_pipeline_auto_confirm_and_reinject},
        {"pipeline reject pending action", test_pipeline_reject_action},
        {"manual wiring bridge", test_manual_wiring_bridge_with_intent_definition_only},
        {"validasi ketat JSON v5 phase_5 & phase_6", test_v5_validation_for_phase5_and_phase6},
    };

    int failed = 0;
    std::cout << "=== INTENT-PIPELINE V5 TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
