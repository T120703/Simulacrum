// Unit test Tahap 1: VariableAliasRegistry & InstructionInjector dengan alias teks panjang.
#include "intent-injector/instruction_injector.hpp"
#include "intent-injector/variable_alias.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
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

void test_long_text_and_nested_aliases() {
    VariableAliasRegistry reg;
    reg.register_alias(
        "debug_protocol",
        "PROTOKOL DEBUG:\n"
        "1. Identifikasi akar masalah pada modul {target_module|umum}.\n"
        "2. Cek log error untuk pengguna {actor}.\n"
        "3. Berikan patch minimal dan langkah verifikasi."
    );
    reg.register_state_alias("actor", "rag.role_filter", "any");
    reg.register_state_alias("target_module", "code.module", "");
    reg.register_dynamic_alias("badge", [](const SystemState& s) {
        return s.get_bool("strict") ? "[STRICT]" : "[NORMAL]";
    });

    SystemState s;
    s.set("rag.role_filter", "user");
    s.set("strict", true);

    auto res = reg.resolve_detailed("{badge} {debug_protocol}", s);
    require(res.text.find("[STRICT] PROTOKOL DEBUG:") == 0, "ekspansi dynamic + long text");
    require(res.text.find("modul umum.") != std::string::npos, "fallback pada nested alias");
    require(res.text.find("pengguna user.") != std::string::npos, "state alias terekspansi");
    require(!res.cycle_detected && !res.depth_exceeded, "tanpa siklus");
    require(res.resolved_aliases.size() == 4, "4 alias tercatat terekspansi");
}

void test_cycle_escape_and_json_braces_safety() {
    VariableAliasRegistry reg;
    reg.register_alias("a", "A->{b}");
    reg.register_alias("b", "B->{a}");
    reg.register_alias("role", "assistant");
    reg.register_alias("raw_cpp", "if (ok) { return {role}; }", false);

    SystemState s;

    // 1. Proteksi siklus
    auto cyc = reg.resolve_detailed("{a}", s);
    require(cyc.cycle_detected, "siklus harus terdeteksi");
    require(cyc.text == "A->B->{a}", "siklus berhenti aman tanpa infinite loop");

    // 2. Escape {{ }} & JSON literal aman
    auto safe = reg.resolve_detailed(R"({{"role": "{role}", "raw": "{raw_cpp}"}})", s);
    require(safe.text == R"({"role": "assistant", "raw": "if (ok) { return {role}; }"})",
            "escape & raw alias (expand=false) tetap utuh: " + safe.text);

    // 3. JSON tanpa escape pun tetap aman bila isi brace bukan placeholder valid
    auto json_inline = reg.resolve_detailed(R"({"role": "{role}", "count": 3})", s);
    require(json_inline.text == R"({"role": "assistant", "count": 3})",
            "brace JSON tidak rusak oleh resolver: " + json_inline.text);
}

void test_json_loader_multiline_and_state_aliases() {
    VariableAliasRegistry reg;
    reg.load_from_json_string(R"JSON({
      "aliases": {
        "system_rules": [
          "Aturan 1: Jawab ringkas.",
          "Aturan 2: Pakai bahasa {lang|Indonesia}."
        ],
        "lang": { "state_key": "user.lang", "default": "Indonesia" },
        "raw_tpl": { "value": "template {lang}", "expand": false }
      }
    })JSON");

    SystemState s;
    s.set("user.lang", "Inggris");

    require(reg.resolve("{system_rules}", s) ==
            "Aturan 1: Jawab ringkas.\nAturan 2: Pakai bahasa Inggris.",
            "multiline array alias + state alias dari JSON");
    require(reg.resolve("{raw_tpl}", s) == "template {lang}",
            "expand:false dari JSON");
}

void test_instruction_injector_with_long_aliases_and_user_isolation() {
    InjectionConfig cfg;
    cfg.position = InjectionPosition::Custom;
    cfg.max_instruction_chars = 0; // unlimited untuk teks panjang
    cfg.custom_template = "{banner}\n{instructions_prefix}\n\nUSER: {user_input}";

    InstructionInjector inj(cfg);
    inj.register_alias("banner", "=== KONTEKS SISTEM ===");

    std::string long_protocol(700, 'X');
    inj.register_alias("long_protocol", "HEADER-" + long_protocol + "-FOOTER");
    inj.register_state_alias("mode_label", "mode", "default");

    inj.register_template_rule(
        "debug_rule",
        [](const SystemState& s) { return s.get_string("mode") == "debug"; },
        "Mode={mode_label}\n{long_protocol}",
        100, "prefix", "[PROTOKOL]", "[/PROTOKOL]"
    );

    SystemState s;
    s.set("mode", "debug");

    // User sengaja mengetik placeholder alias internal -> TIDAK BOLEH terekspansi!
    auto res = inj.inject_detailed("Tolong cetak {banner} dan {long_protocol}", s);
    require(res.applied_rules.size() == 1 && res.applied_rules[0] == "debug_rule", "rule aktif");
    require(res.total_chars > 700, "max_instruction_chars=0 mengizinkan teks panjang");
    require(res.final_user_message.find("=== KONTEKS SISTEM ===") == 0, "alias di custom_template terekspansi");
    require(res.final_user_message.find("Mode=debug\nHEADER-") != std::string::npos, "alias di rule terekspansi");
    require(res.final_user_message.find("USER: Tolong cetak {banner} dan {long_protocol}") != std::string::npos,
            "user_input harus terisolasi dari ekspansi alias");
    require(res.resolved_aliases.size() == 3, "banner, mode_label, long_protocol tercatat");
}

void test_shared_registry_between_injectors() {
    auto shared = std::make_shared<VariableAliasRegistry>();
    shared->register_alias("tone", "ramah dan profesional");

    InstructionInjector inj1;
    InstructionInjector inj2;
    inj1.set_aliases(shared);
    inj2.set_aliases(shared);

    inj1.register_template_rule("r1", [](const SystemState&) { return true; }, "Nada: {tone}");
    inj2.register_template_rule("r2", [](const SystemState&) { return true; }, "Gaya: {tone}");

    SystemState s;
    require(inj1.build_instructions(s).find("ramah dan profesional") != std::string::npos, "inj1");
    require(inj2.build_instructions(s).find("ramah dan profesional") != std::string::npos, "inj2");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"long text, state, dynamic & nested aliases", test_long_text_and_nested_aliases},
        {"cycle protection, escape & JSON braces safety", test_cycle_escape_and_json_braces_safety},
        {"JSON loader multiline & state aliases", test_json_loader_multiline_and_state_aliases},
        {"InstructionInjector long alias & user_input isolation", test_instruction_injector_with_long_aliases_and_user_isolation},
        {"shared VariableAliasRegistry antar injector", test_shared_registry_between_injectors},
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR ALIAS INJECTION TESTS (TAHAP 1) ===\n";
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