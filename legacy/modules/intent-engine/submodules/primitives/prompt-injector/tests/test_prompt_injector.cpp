// Unit test modul prompt-injector: aliases, instruction injection, config parsing, and recognizer integration.
#include "intent-recognizer/intent_recognizer.hpp"
#include "prompt-injector/inject_config.hpp"
#include "prompt-injector/instruction_injector.hpp"
#include "prompt-injector/variable_alias.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace simulacrum::intent;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

class MockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int dimension() const override { return 3; }
    std::string identity_fingerprint() const override { return "prompt-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string normalized = text;
        std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        std::vector<float> result = {0.0f, 0.0f, 0.0f};
        if (normalized.find("halo") != std::string::npos) result[0] = 1.0f;
        else if (normalized.find("debug") != std::string::npos || normalized.find("bug") != std::string::npos) result[1] = 1.0f;
        else result[2] = 1.0f;
        return result;
    }

private:
    bool ready_ = false;
};

void test_long_text_and_nested_aliases() {
    VariableAliasRegistry registry;
    registry.register_alias(
        "debug_protocol",
        "PROTOKOL DEBUG:\n"
        "1. Identifikasi akar masalah pada modul {target_module|umum}.\n"
        "2. Cek log error untuk pengguna {actor}.\n"
        "3. Berikan patch minimal dan langkah verifikasi.");
    registry.register_state_alias("actor", "rag.role_filter", "any");
    registry.register_state_alias("target_module", "code.module", "");
    registry.register_dynamic_alias("badge", [](const SystemState& state) {
        return state.get_bool("strict") ? "[STRICT]" : "[NORMAL]";
    });

    SystemState state;
    state.set("rag.role_filter", "user");
    state.set("strict", true);

    const auto result = registry.resolve_detailed("{badge} {debug_protocol}", state);
    require(result.text.find("[STRICT] PROTOKOL DEBUG:") == 0, "dynamic + long text expansion");
    require(result.text.find("modul umum.") != std::string::npos, "fallback pada nested alias");
    require(result.text.find("pengguna user.") != std::string::npos, "state alias terekspansi");
    require(!result.cycle_detected && !result.depth_exceeded, "tanpa siklus");
    require(result.resolved_aliases.size() == 4, "4 alias terdaftar terekspansi");
}

void test_cycle_escape_and_json_braces_safety() {
    VariableAliasRegistry registry;
    registry.register_alias("a", "A->{b}");
    registry.register_alias("b", "B->{a}");
    registry.register_alias("role", "assistant");
    registry.register_alias("raw_cpp", "if (ok) { return {role}; }", false);

    const SystemState state;
    const auto cycle = registry.resolve_detailed("{a}", state);
    require(cycle.cycle_detected, "siklus harus terdeteksi");
    require(cycle.text == "A->B->{a}", "siklus berhenti tanpa infinite loop");

    const auto safe = registry.resolve_detailed(R"({{"role": "{role}", "raw": "{raw_cpp}"}})", state);
    require(safe.text == R"({"role": "assistant", "raw": "if (ok) { return {role}; }"})",
            "escape dan raw alias tetap utuh: " + safe.text);

    const auto inline_json = registry.resolve_detailed(R"({"role": "{role}", "count": 3})", state);
    require(inline_json.text == R"({"role": "assistant", "count": 3})",
            "brace JSON aman: " + inline_json.text);
}

void test_json_loader_multiline_and_state_aliases() {
    VariableAliasRegistry registry;
    registry.load_from_json_string(R"JSON({
      "aliases": {
        "system_rules": [
          "Aturan 1: Jawab ringkas.",
          "Aturan 2: Pakai bahasa {lang|Indonesia}."
        ],
        "lang": { "state_key": "user.lang", "default": "Indonesia" },
        "raw_tpl": { "value": "template {lang}", "expand": false }
      }
    })JSON");

    SystemState state;
    state.set("user.lang", "Inggris");
    require(registry.resolve("{system_rules}", state) ==
                "Aturan 1: Jawab ringkas.\nAturan 2: Pakai bahasa Inggris.",
            "multiline alias dan alias state dari JSON");
    require(registry.resolve("{raw_tpl}", state) == "template {lang}", "expand:false dari JSON");
}

void test_instruction_injector_with_long_aliases_and_user_isolation() {
    InjectionConfig config;
    config.position = InjectionPosition::Custom;
    config.max_instruction_chars = 0;
    config.custom_template = "{banner}\n{instructions_prefix}\n\nUSER: {user_input}";

    InstructionInjector injector(config);
    injector.register_alias("banner", "=== KONTEKS SISTEM ===");
    const std::string long_protocol(700, 'X');
    injector.register_alias("long_protocol", "HEADER-" + long_protocol + "-FOOTER");
    injector.register_state_alias("mode_label", "mode", "default");
    injector.register_template_rule(
        "debug_rule",
        [](const SystemState& state) { return state.get_string("mode") == "debug"; },
        "Mode={mode_label}\n{long_protocol}",
        100, "prefix", "[PROTOKOL]", "[/PROTOKOL]");

    SystemState state;
    state.set("mode", "debug");
    const auto result = injector.inject_detailed("Tolong cetak {banner} dan {long_protocol}", state);
    require(result.applied_rules.size() == 1 && result.applied_rules[0] == "debug_rule", "rule aktif");
    require(result.total_chars > 700, "max_instruction_chars=0 mengizinkan teks panjang");
    require(result.final_user_message.find("=== KONTEKS SISTEM ===") == 0, "alias custom_template terekspansi");
    require(result.final_user_message.find("Mode=debug\nHEADER-") != std::string::npos, "alias rule terekspansi");
    require(result.final_user_message.find("USER: Tolong cetak {banner} dan {long_protocol}") != std::string::npos,
            "user_input terisolasi dari ekspansi alias");
    require(result.resolved_aliases.size() == 3, "banner, mode_label, long_protocol tercatat");
}

void test_shared_registry_between_injectors() {
    auto shared = std::make_shared<VariableAliasRegistry>();
    shared->register_alias("tone", "ramah dan profesional");

    InstructionInjector first;
    InstructionInjector second;
    first.set_aliases(shared);
    second.set_aliases(shared);
    first.register_template_rule("r1", [](const SystemState&) { return true; }, "Nada: {tone}");
    second.register_template_rule("r2", [](const SystemState&) { return true; }, "Gaya: {tone}");

    const SystemState state;
    require(first.build_instructions(state).find("ramah dan profesional") != std::string::npos, "injector pertama");
    require(second.build_instructions(state).find("ramah dan profesional") != std::string::npos, "injector kedua");
}

void test_injector_with_intent_recognizer() {
    auto definitions = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 5,
      "phase_1_classify": {
        "defaults": { "threshold": 0.5, "top_k": 3 },
        "calibration": { "centering": false },
        "intents": [
          { "key": "greeting", "examples": ["halo"] },
          { "key": "domain.code", "examples": ["debug bug"] }
        ]
      }
    })JSON"));

    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer recognizer(adapter, definitions);
    require(recognizer.build_prototypes(), "build prototypes");

    IntentQuery query;
    query.text = "halo";
    const auto intent_result = recognizer.process(query);

    InstructionInjector injector;
    injector.register_rule({
        "greet_rule",
        [](const SystemState& state) { return state.get_bool("intent.has.greeting"); },
        [](const SystemState&) { return "Sapa pengguna dengan ramah."; },
        100, "prefix", "[SAPA]", ""});

    const auto result = injector.inject_detailed("halo", intent_result.state);
    require(result.applied_rules.size() == 1, "rule aktif dari state IntentRecognizer");
    require(result.final_user_message.find("[SAPA]") != std::string::npos, "tag ada");
    require(result.final_user_message.find("halo") != std::string::npos, "input asli ada");
}

void test_inject_config_json_v5_and_validation() {
    const char* document = R"JSON({
      "version": 5,
      "phase_1_classify": {
        "defaults": { "threshold": 0.5 },
        "calibration": { "centering": false },
        "intents": [
          { "key": "domain.code", "examples": ["debug bug"] }
        ]
      },
      "phase_6_inject": {
        "enabled": true,
        "position": "prefix",
        "max_instruction_chars": 0,
        "aliases": {
          "file": { "state_key": "code.file", "default": "main.cpp" },
          "proto": ["Langkah 1: Cek {file}", "Langkah 2: Patch minimal."]
        },
        "rules": [
          {
            "name": "code_rule",
            "priority": 100,
            "open_tag": "[DEBUG]",
            "template": "{proto}",
            "conditions": [
              { "source": "intent", "key": "domain.code", "op": "active", "min_score": 0.6 }
            ]
          }
        ]
      }
    })JSON";

    auto definitions = std::make_shared<IntentDefinitionSet>(
        parse_definitions(document, DefinitionParseOptions{true}));
    const auto config = parse_inject_config_from_document(document, definitions.get());
    require(config.configured && config.rules.size() == 1, "parse phase_6_inject dari dokumen v5");

    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer recognizer(adapter, definitions);
    require(recognizer.build_prototypes(), "build prototypes");

    InstructionInjector injector;
    configure_injector_from_config(injector, config);
    IntentQuery query;
    query.text = "tolong debug bug ini";
    query.state.set("code.file", "engine.cpp");
    const auto intent_result = recognizer.process(query);

    const auto result = inject_with_intent(injector, config, query.text, intent_result);
    require(result.applied_rules.size() == 1 && result.applied_rules[0] == "code_rule",
            "rule terpicu oleh IntentResult");
    require(result.final_user_message.find("Langkah 1: Cek engine.cpp") != std::string::npos,
            "alias ter-expand");
    require(!intent_result.state.has("__intent_rule.code_rule"), "state caller tidak tercemar key internal");

    const auto throws = [&](const char* json_text) {
        try {
            parse_inject_phase_json(json_text, definitions.get());
            return false;
        } catch (const std::exception&) {
            return true;
        }
    };
    require(throws(R"({"aliases":{"state.bad":"x"}})"), "tolak alias berawalan state.");
    require(throws(R"({"rules":[{"name":"r1","template":"hi","conditions":[{"source":"intent","key":"hantu","op":"active"}]}]})"),
            "tolak referensi intent tidak dikenal");
    require(throws(R"({"position":"tengah"})"), "tolak position tidak valid");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"long text, state, dynamic & nested aliases", test_long_text_and_nested_aliases},
        {"cycle protection, escape & JSON braces safety", test_cycle_escape_and_json_braces_safety},
        {"JSON loader multiline & state aliases", test_json_loader_multiline_and_state_aliases},
        {"InstructionInjector long alias & user_input isolation", test_instruction_injector_with_long_aliases_and_user_isolation},
        {"shared VariableAliasRegistry antar injector", test_shared_registry_between_injectors},
        {"InstructionInjector terintegrasi dengan IntentRecognizer", test_injector_with_intent_recognizer},
        {"inject_config parser JSON v5 & validasi", test_inject_config_json_v5_and_validation},
    };

    int failed = 0;
    std::cout << "=== PROMPT-INJECTOR TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try {
            fn();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
