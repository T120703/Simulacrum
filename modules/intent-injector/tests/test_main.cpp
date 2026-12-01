// Unit test intent-injector dengan MockAdapter (deterministik, tanpa model).
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/instruction_injector.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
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

// =============================================================================
// MOCK ADAPTER — 6 dimensi berbasis keyword, deterministik
// =============================================================================
class MockAdapter : public EmbeddingAdapter {
public:
    std::string fp = "mock-v1";
    bool fail_embed = false;

    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 6; }
    std::string identity_fingerprint() const override { return fp; }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_ || fail_embed) return {};
        std::string t = text;
        std::transform(t.begin(), t.end(), t.begin(), ::tolower);
        static const std::vector<std::vector<std::string>> kw = {
            {"halo", "hai", "hello"},                      // 0: greeting
            {"apa", "bagaimana", "kenapa"},                // 1: question
            {"debug", "bug", "error", "kode"},             // 2: code
            {"saya katakan", "pesan saya", "saya bilang"},  // 3: rag user
            {"jawabanmu", "responsmu", "kamu jawab"},      // 4: rag assistant
            {"terima kasih", "thanks"}                     // 5: thanks
        };
        std::vector<float> v(6, 0.05f);
        for (size_t d = 0; d < kw.size(); ++d)
            for (const auto& k : kw[d])
                if (t.find(k) != std::string::npos) v[d] += 1.0f;
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kDefsJson = R"JSON({
  "version": 2,
  "defaults": { "threshold": 0.5, "top_k": 3 },
  "intents": [
    { "key": "greeting", "examples": ["halo", "hai", "hello"],
      "state_enrichment": { "hint.greet": "true" } },
    { "key": "question", "examples": ["apa itu", "bagaimana cara", "kenapa begitu"] },
    { "key": "code.debug", "examples": ["debug kode ini", "perbaiki bug", "error kode"],
      "trigger": { "conditions": [ { "key": "mode", "op": "eq", "value": "code" } ] },
      "state_enrichment": { "procedure": "debug_protocol" } },
    { "key": "context_pressure",
      "trigger": { "conditions": [ { "key": "context_usage_percent", "op": "gt", "value": 80 } ] },
      "state_enrichment": { "hint.brevity": "true" } }
  ]
})JSON";

std::shared_ptr<IntentDefinitionSet> make_defs() {
    return std::make_shared<IntentDefinitionSet>(parse_definitions(kDefsJson));
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() /
               ("intent-injector-test-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};

// =============================================================================
// TESTS
// =============================================================================
void test_system_state() {
    SystemState s;
    s.set("a", 42); s.set("b", 3.5f); s.set("c", true); s.set("d", "teks");
    require(s.get_int("a") == 42, "get_int");
    require(std::abs(s.get_float("b") - 3.5f) < 1e-4, "get_float");
    require(s.get_bool("c"), "get_bool");
    require(s.get_string("d") == "teks", "get_string");
    require(s.get_int("missing", 7) == 7, "default value");
    require(!s.has("missing"), "has");
}

void test_definitions_parse_and_validate() {
    auto set = parse_definitions(kDefsJson);
    require(set.intents.size() == 4, "jumlah intent");
    require(set.default_top_k == 3, "default top_k");
    require(set.find("greeting")->threshold == 0.5f, "threshold inherit default");
    require(set.find("context_pressure")->threshold == 0.0f, "state-only threshold default 0");
    require(set.find("code.debug")->has_trigger() && set.find("code.debug")->has_text(), "hybrid");
    require(set.find("tidak_ada") == nullptr, "find null");

    auto throws = [](const char* json) {
        try { parse_definitions(json); return false; }
        catch (const std::exception&) { return true; }
    };
    require(throws(R"({"intents":[{"key":"a","examples":["x"]},{"key":"a","examples":["y"]}]})"),
            "key duplikat harus ditolak");
    require(throws(R"({"intents":[{"key":"a","trigger":{"conditions":[{"key":"k","op":"salah","value":1}]}}]})"),
            "op tidak dikenal harus ditolak");
    require(throws(R"({"intents":[{"key":"a"}]})"),
            "intent tanpa examples & trigger harus ditolak");
}

void test_trigger_ops() {
    SystemState s;
    s.set("usage", 95.0f);
    s.set("mode", "chat");
    s.set("note", "hello world");

    require(evaluate_condition({"usage", StateOp::Gt, "80"}, s), "gt numerik");
    require(!evaluate_condition({"usage", StateOp::Lt, "80"}, s), "lt numerik");
    require(evaluate_condition({"mode", StateOp::Eq, "chat"}, s), "eq string");
    require(evaluate_condition({"mode", StateOp::Contains, "ha"}, s), "contains");
    require(evaluate_condition({"mode", StateOp::Exists, ""}, s), "exists");
    require(evaluate_condition({"absen", StateOp::NotExists, ""}, s), "not_exists");
    require(!evaluate_condition({"mode", StateOp::Gt, "1"}, s), "gt pada non-numerik = false");

    StateTrigger any;
    any.match_any = true;
    any.conditions = {{"usage", StateOp::Lt, "10"}, {"mode", StateOp::Eq, "chat"}};
    require(evaluate_trigger(any, s), "match_any");
    any.match_any = false;
    require(!evaluate_trigger(any, s), "match_all");
    require(!evaluate_trigger(StateTrigger{}, s), "trigger kosong = false");
}

void test_classifier_build_and_classify() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentClassifier c(adapter, make_defs());

    std::string err;
    require(c.build_prototypes(&err), "build_prototypes: " + err);
    require(c.prototype_count() == 3, "3 text intent");

    auto m = c.classify("halo halo", 3);
    require(!m.empty() && m[0].key == "greeting", "greeting teratas");
    require(m[0].accepted, "greeting accepted");
    require(m[0].score > m[1].score, "sorted desc");

    auto m2 = c.classify("apa bagaimana kenapa", 1);
    require(m2.size() == 1 && m2[0].key == "question", "top_k=1 question");

    adapter->fail_embed = true;
    require(c.classify("halo", 3).empty(), "embed gagal → {}");
}

void test_prototype_persistence(const TempDir& tmp) {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentClassifier c1(adapter, make_defs());
    require(c1.build_prototypes(), "build");

    const auto path = (tmp.path / "proto.bin").string();
    require(c1.save_prototypes(path), "save");

    IntentClassifier c2(adapter, make_defs());
    require(c2.load_prototypes(path), "load fingerprint cocok");
    require(c2.classify("halo", 1)[0].key == "greeting", "hasil konsisten");

    adapter->fp = "mock-v2"; // identitas berubah → cache harus invalid
    IntentClassifier c3(adapter, make_defs());
    require(!c3.load_prototypes(path), "fingerprint mismatch harus ditolak");
}

void test_enricher_default_and_custom() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "intents": [
        { "key": "alpha", "examples": ["a"], "threshold": 0,
          "state_enrichment": {
            "out.key": "{key}", "out.from_state": "{state.x}", "shared": "alpha" } },
        { "key": "beta", "examples": ["b"], "threshold": 0,
          "state_enrichment": { "shared": "beta" } }
      ]
    })JSON"));

    StateEnricher e(defs);
    SystemState base;
    base.set("x", 42);
    base.set("shared", "base-wins");

    IntentMatch a; a.key = "alpha"; a.score = 0.9f; a.accepted = true;
    IntentMatch b; b.key = "beta";  b.score = 0.8f; b.accepted = true;

    auto out = e.enrich({a, b}, base);
    require(out.get_string("intent.primary") == "alpha", "diagnostik primary");
    require(out.get_bool("intent.has.beta"), "diagnostik has");
    require(out.get_string("out.key") == "alpha", "placeholder {key}");
    require(out.get_string("out.from_state") == "42", "placeholder {state.x}");
    require(out.get_string("shared") == "base-wins", "base tidak di-overwrite");

    // Tanpa nilai base: skor tertinggi menang
    auto out2 = e.enrich({a, b}, SystemState{});
    require(out2.get_string("shared") == "alpha", "skor tertinggi menang");

    // Custom berjalan setelah default, boleh overwrite
    e.set_enricher([](const std::vector<IntentMatch>&, const SystemState&, SystemState& o) {
        o.set("shared", "custom");
        o.set("custom.ran", true);
    });
    auto out3 = e.enrich({a}, SystemState{});
    require(out3.get_string("shared") == "custom", "custom overwrite");
    require(out3.get_bool("custom.ran"), "custom dipanggil");
    require(out3.has("intent.primary"), "default tetap jalan sebelum custom");

    e.set_default_enabled(false);
    auto out4 = e.enrich({a}, SystemState{});
    require(!out4.has("intent.primary"), "default dimatikan");
    require(out4.get_string("shared") == "custom", "custom tetap jalan");
}

void test_recognizer_text_only() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, make_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "halo halo";
    auto res = r.process(q);
    require(res.ok() && res.mode == "text", "mode text");
    require(res.primary_intent == "greeting", "primary greeting");
    require(res.state.get_bool("hint.greet"), "enrichment greeting");
    require(res.state_matches.empty(), "tanpa state → tanpa trigger");
}

void test_recognizer_state_only() {
    IntentRecognizer r(nullptr, make_defs()); // tanpa adapter!
    require(r.build_prototypes() == false, "text intent butuh adapter");
    // Tetap bisa proses state-only:
    IntentQuery q;
    q.state.set("context_usage_percent", 95.0f);
    auto res = r.process(q);
    require(res.ok() && res.mode == "state", "mode state");
    require(res.primary_intent == "context_pressure", "primary dari state");
    require(res.confidence == 1.0f, "skor trigger = 1.0");
    require(res.state.get_bool("hint.brevity"), "enrichment state");
}

void test_recognizer_hybrid_gate() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, make_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "debug bug error kode";
    q.state.set("mode", "chat"); // gate TERTUTUP
    auto res = r.process(q);
    require(res.mode == "hybrid", "mode hybrid");
    require(!res.matches.empty() && res.matches[0].key == "code.debug", "kandidat code");
    require(!res.matches[0].accepted, "gate tertutup → rejected");
    require(res.primary_intent.empty(), "tidak ada primary");

    q.state.set("mode", "code"); // gate TERBUKA
    auto res2 = r.process(q);
    require(res2.matches[0].accepted, "gate terbuka → accepted");
    require(res2.matches[0].source == IntentSource::Hybrid, "source hybrid");
    require(res2.primary_intent == "code.debug", "primary code.debug");
    require(res2.state.get_string("procedure") == "debug_protocol", "enrichment hybrid");
}

void test_recognizer_not_ready_and_disabled() {
    auto adapter = std::make_shared<MockAdapter>(); // belum initialize
    IntentRecognizer r(adapter, make_defs());

    IntentQuery q;
    q.text = "halo";
    q.state.set("context_usage_percent", 95.0f);
    auto res = r.process(q);
    require(res.status == IntentStatus::NotReady, "adapter belum siap → NotReady");
    require(res.state_matches.size() == 1, "jalur state tetap bekerja");

    r.set_enabled(false);
    auto res2 = r.process(q);
    require(res2.status == IntentStatus::Disabled && !res2.enabled, "disabled");
    require(res2.matches.empty() && res2.state_matches.empty(), "disabled: kosong");
    require(res2.state.get_float("context_usage_percent") > 94.0f, "state passthrough");
}

void test_injector_helper() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, make_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "halo halo";
    auto res = r.process(q);

    // Caller memutuskan sendiri memakai injector:
    InstructionInjector inj;
    inj.register_rule({
        "greet_rule",
        [](const SystemState& s) { return s.get_bool("intent.has.greeting"); },
        [](const SystemState&) { return "Sapa pengguna dengan ramah."; },
        100, "prefix", "[SAPA]", ""
    });
    auto text = inj.inject("halo", res.state);
    require(text.find("[SAPA]") != std::string::npos, "rule aktif dari enriched state");
    require(text.find("halo") != std::string::npos, "input asli tetap ada");

    auto detailed = inj.inject_detailed("halo", res.state);
    require(detailed.applied_rules.size() == 1, "applied_rules");
}

} // namespace

int main() {
    struct Case { const char* name; std::function<void(const TempDir&)> fn; };
    const std::vector<Case> suite = {
        {"system_state typed",            [](const TempDir&) { test_system_state(); }},
        {"definitions parse & validate",  [](const TempDir&) { test_definitions_parse_and_validate(); }},
        {"trigger ops",                   [](const TempDir&) { test_trigger_ops(); }},
        {"classifier build & classify",   [](const TempDir&) { test_classifier_build_and_classify(); }},
        {"prototype persistence",         [](const TempDir& t) { test_prototype_persistence(t); }},
        {"enricher default & custom",     [](const TempDir&) { test_enricher_default_and_custom(); }},
        {"recognizer text-only",          [](const TempDir&) { test_recognizer_text_only(); }},
        {"recognizer state-only",         [](const TempDir&) { test_recognizer_state_only(); }},
        {"recognizer hybrid gate",        [](const TempDir&) { test_recognizer_hybrid_gate(); }},
        {"recognizer not-ready/disabled", [](const TempDir&) { test_recognizer_not_ready_and_disabled(); }},
        {"instruction injector helper",   [](const TempDir&) { test_injector_helper(); }},
    };

    TempDir tmp;
    int failed = 0;
    std::cout << "=== INTENT-INJECTOR UNIT TESTS (mock, tanpa model) ===\n";
    for (const auto& c : suite) {
        try {
            c.fn(tmp);
            std::cout << "[PASS] " << c.name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << c.name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}