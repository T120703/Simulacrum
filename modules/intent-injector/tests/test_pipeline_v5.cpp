// Unit test Tahap 3: Integrasi JSON v5 (phase_5_actions & phase_6_inject) + IntentPipeline.
#include "intent-injector/intent_pipeline.hpp"

#include <cmath>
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
    int  dimension() const override { return 3; }
    std::string identity_fingerprint() const override { return "pipe-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> v = {0.0f, 0.0f, 0.0f};
        if (t.find("debug") != std::string::npos || t.find("bug") != std::string::npos ||
            t.find("main.cpp") != std::string::npos) {
            v[0] = 1.0f;
        } else if (t.find("halo") != std::string::npos) {
            v[1] = 1.0f;
        } else {
            v[2] = 1.0f;
        }
        return v;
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
    "by_intent": {
      "domain.code": { "procedure": "debug_protocol" }
    }
  },
  "phase_5_actions": {
    "enabled": true,
    "default_function_policy": "auto",
    "default_program_policy": "confirm",
    "allow_external_programs": true,
    "allowed_programs": ["echo"],
    "actions": [
      {
        "name": "auto_analyzer",
        "kind": "function",
        "target": "analyze_bug",
        "args": ["{target_file}"],
        "policy": "auto",
        "priority": 100,
        "output_state_key": "tool.analysis",
        "description": "Analisis cepat in-process",
        "conditions": [
          { "source": "intent", "key": "domain.code", "op": "active", "min_score": 0.6 }
        ]
      },
      {
        "name": "confirm_echo",
        "kind": "program",
        "target": "echo",
        "args": ["DIAG:{target_file}"],
        "policy": "confirm",
        "priority": 50,
        "output_state_key": "tool.diag",
        "description": "Cetak diagnostik via program eksternal",
        "conditions": [
          { "source": "intent", "key": "domain.code", "op": "active" }
        ]
      }
    ]
  },
  "phase_6_inject": {
    "enabled": true,
    "position": "prefix",
    "max_instruction_chars": 0,
    "aliases": {
      "target_file": { "state_key": "code.file", "default": "main.cpp" },
      "analysis_out": { "state_key": "tool.analysis", "default": "(belum tersedia)" },
      "diag_out": { "state_key": "tool.diag", "default": "(menunggu konfirmasi)" },
      "long_debug_protocol": [
        "=== PROTOKOL DEBUGGING PANJANG ===",
        "1. File target: {target_file}",
        "2. Analisis otomatis: {analysis_out}",
        "3. Diagnostik eksternal: {diag_out}",
        "4. Jangan ubah API publik kecuali diminta."
      ]
    },
    "rules": [
      {
        "name": "inject_debug",
        "priority": 100,
        "open_tag": "[DEBUG_CTX]",
        "close_tag": "[/DEBUG_CTX]",
        "template": "{long_debug_protocol}",
        "conditions": [
          { "source": "intent", "key": "domain.code", "op": "active" }
        ]
      }
    ]
  }
})JSON";

void test_full_v5_pipeline_auto_confirm_and_reinject() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kFullV5Json));
    auto adapter = std::make_shared<SimpleMockAdapter>();
    adapter->initialize("");

    IntentPipeline pipe(adapter, defs);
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

    // Fungsi Auto sudah jalan, program RequireConfirmation ditahan
    require(res.state.get_string("tool.analysis") == "null-ptr suspect di engine.cpp",
            "fungsi Auto berjalan & tulis ke state");
    require(res.has_pending_actions() && res.execution.pending.size() == 1,
            "program confirm_echo ditahan menunggu konfirmasi");
    require(res.final_prompt.find("Analisis otomatis: null-ptr suspect di engine.cpp") != std::string::npos,
            "prompt awal sudah berisi output fungsi Auto");
    require(res.final_prompt.find("Diagnostik eksternal: (menunggu konfirmasi)") != std::string::npos,
            "prompt awal pakai default fallback sebelum konfirmasi");

#ifndef _WIN32
    // User menyetujui aksi program -> jalan & otomatis re-inject final_prompt!
    const std::string req_id = res.execution.pending[0].request_id;
    auto c_res = pipe.confirm_action(req_id, res);
    require(c_res.ok(), "confirm_action berhasil: " + c_res.error_message);
    require(!res.has_pending_actions(), "pending kosong setelah confirm");
    require(res.state.get_string("tool.diag") == "DIAG:engine.cpp", "output program masuk state");
    require(res.final_prompt.find("Diagnostik eksternal: DIAG:engine.cpp") != std::string::npos,
            "final_prompt otomatis ter-update setelah konfirmasi");
#endif
}

void test_pipeline_reject_action() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kFullV5Json));
    auto adapter = std::make_shared<SimpleMockAdapter>();
    adapter->initialize("");

    IntentPipeline pipe(adapter, defs);
    require(pipe.build_prototypes(), "build");
    pipe.executor().register_function("analyze_bug", [](const FunctionCallContext&) {
        return FunctionCallOutput{true, 0, "ok", "", {}};
    });

    IntentQuery q;
    q.text = "debug main.cpp";
    auto res = pipe.process(q);
    require(res.has_pending_actions(), "ada pending");

    const std::string req_id = res.execution.pending[0].request_id;
    auto r_res = pipe.reject_action(req_id, res, "tidak perlu");
    require(r_res.status == ActionStatus::Rejected, "status Rejected");
    require(!res.has_pending_actions(), "pending kosong setelah reject");
    require(res.state.get_string("exec.confirm_echo.status") == "rejected",
            "status rejected tercatat di state");
}

void test_v5_validation_for_phase5_and_phase6() {
    auto throws = [](const char* j) {
        try { parse_definitions(j); return false; }
        catch (const std::exception&) { return true; }
    };

    require(throws(R"JSON({
      "version": 5,
      "phase_1_classify": { "intents": [{"key":"a","examples":["x"]}] },
      "phase_5_actions": {
        "actions": [{
          "name": "bad_ref", "kind": "function", "target": "fn",
          "conditions": [{"source":"intent","key":"hantu","op":"active"}]
        }]
      }
    })JSON"), "phase_5 tolak referensi intent tak dikenal");

    require(throws(R"JSON({
      "version": 5,
      "phase_1_classify": { "intents": [{"key":"a","examples":["x"]}] },
      "phase_5_actions": { "default_program_policy": "inherit" }
    })JSON"), "phase_5 tolak default policy 'inherit'");

    require(throws(R"JSON({
      "version": 5,
      "phase_1_classify": { "intents": [{"key":"a","examples":["x"]}] },
      "phase_6_inject": {
        "aliases": { "state.bad": "tidak boleh" }
      }
    })JSON"), "phase_6 tolak nama alias diawali 'state.'");

    require(throws(R"JSON({
      "version": 5,
      "phase_1_classify": { "intents": [{"key":"a","examples":["x"]}] },
      "phase_6_inject": {
        "rules": [{
          "name": "r1", "template": "hi",
          "conditions": [{"source":"intent","key":"tidak_ada","op":"active"}]
        }]
      }
    })JSON"), "phase_6 tolak referensi intent tak dikenal");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"full JSON v5 pipeline (Auto + Confirm + Re-inject)", test_full_v5_pipeline_auto_confirm_and_reinject},
        {"pipeline reject pending action", test_pipeline_reject_action},
        {"validasi ketat JSON v5 phase_5 & phase_6", test_v5_validation_for_phase5_and_phase6},
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR PIPELINE V5 TESTS (TAHAP 3) ===\n";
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