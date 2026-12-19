// Test filter bertahap: trigger berbasis aktivasi intent lain.
#include "intent-recognizer/intent_recognizer.hpp"

#include <algorithm>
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

class MockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 7; }
    std::string identity_fingerprint() const override { return "mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_) return {};
        std::string t = text;
        std::transform(t.begin(), t.end(), t.begin(), ::tolower);
        static const std::vector<std::vector<std::string>> kw = {
            {"halo", "hai"}, {"apa", "bagaimana", "kenapa"},
            {"debug", "bug", "error", "kode"},
            {"saya katakan", "pesan saya"}, {"jawabanmu"}, {"terima kasih"}
        };
        std::vector<float> v(7, 0.0f);
        bool matched = false;
        for (size_t d = 0; d < kw.size(); ++d) {
            for (const auto& k : kw[d]) {
                if (t.find(k) != std::string::npos) {
                    v[d] += 1.0f;
                    matched = true;
                }
            }
        }
        if (!matched) v[6] = 1.0f;
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kStagedDefs = R"JSON({
  "version": 3,
  "defaults": { "threshold": 0.5, "top_k": 5 },
  "intents": [
    { "key": "domain.rag",
      "examples": ["apa yang saya katakan", "pesan saya"],
      "state_enrichment": { "filter": "coarse" } },
    { "key": "filter.user",
      "trigger": { "conditions": [
        { "source": "intent", "key": "domain.rag", "op": "active" },
        { "key": "role", "op": "eq", "value": "user" } ] },
      "state_enrichment": { "filter": "user" } },
    { "key": "filter.user.strict",
      "trigger": { "conditions": [
        { "source": "intent", "key": "filter.user", "op": "active" },
        { "key": "strict", "op": "eq", "value": "true" } ] },
      "state_enrichment": { "filter": "user-strict" } },
    { "key": "greeting", "examples": ["halo", "hai"], "threshold": 0.8 },
    { "key": "chat.fallback",
      "trigger": { "conditions": [
        { "source": "intent", "key": "greeting", "op": "not_active" },
        { "source": "intent", "key": "domain.rag", "op": "not_active" } ] },
      "state_enrichment": { "procedure": "general_chat" } },
    { "key": "code.debug", "examples": ["debug bug error kode"],
      "trigger": { "conditions": [
        { "source": "intent", "key": "context_pressure", "op": "active" } ] } },
    { "key": "context_pressure",
      "trigger": { "conditions": [ { "key": "usage", "op": "gt", "value": 80 } ] } }
  ]
})JSON";

std::shared_ptr<IntentDefinitionSet> staged_defs() {
    return std::make_shared<IntentDefinitionSet>(parse_definitions(kStagedDefs));
}

bool has_state_match(const IntentResult& r, const std::string& key) {
    for (const auto& m : r.state_matches) if (m.key == key) return true;
    return false;
}

// ---------------------------------------------------------------------------
void test_staged_chain_and_enrichment_precedence() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build prototypes");

    IntentQuery q;
    q.text = "apa yang saya katakan";
    q.state.set("role", "user");
    q.state.set("strict", true);
    auto res = r.process(q);

    require(res.ok(), "status ok");
    require(res.primary_intent == "domain.rag", "primary tetap intent teks");
    require(has_state_match(res, "filter.user"), "tahap 1 fires");
    require(has_state_match(res, "filter.user.strict"), "tahap 2 fires");
    require(!has_state_match(res, "chat.fallback"), "fallback tidak fires");
    require(res.state_matches.front().key == "filter.user.strict",
            "state_matches terdalam dulu");
    require(res.max_stage == 2, "max_stage = 2");
    require(res.state.get_string("filter") == "user-strict",
            "refinement tahap dalam menimpa nilai kasar");
    require(res.state.get_string("intent.primary") == "domain.rag",
            "diagnostik primary konsisten");
}

void test_stage_gates_close_when_dependency_inactive() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "apa yang saya katakan";
    q.state.set("role", "assistant"); // gate tahap 1 tertutup
    q.state.set("strict", true);
    auto res = r.process(q);

    require(!has_state_match(res, "filter.user"), "tahap 1 tidak fires");
    require(!has_state_match(res, "filter.user.strict"), "tahap 2 ikut tidak fires");
    require(res.state.get_string("filter") == "coarse", "nilai kasar bertahan");
    require(res.max_stage == 0, "tidak ada stage dalam yang accepted");
}

void test_not_active_fallback() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build");

    IntentQuery greet;
    greet.text = "halo";
    auto rg = r.process(greet);
    require(rg.primary_intent == "greeting", "greeting accepted");
    require(!has_state_match(rg, "chat.fallback"), "fallback tertutup saat greeting aktif");

    IntentQuery unknown;
    unknown.text = "zzz tidak dikenal";
    auto ru = r.process(unknown);
    require(has_state_match(ru, "chat.fallback"), "fallback fires saat semua tidak aktif");
    require(ru.primary_intent == "chat.fallback", "primary jatuh ke state match");
    require(ru.state.get_string("procedure") == "general_chat", "enrichment fallback");
}

void test_hybrid_gate_from_state_intent() {
    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, staged_defs());
    require(r.build_prototypes(), "build");

    IntentQuery q;
    q.text = "debug bug error kode";
    q.state.set("usage", 95.0f);
    auto hot = r.process(q);
    require(!hot.matches.empty() && hot.matches[0].key == "code.debug", "kandidat code");
    require(hot.matches[0].accepted, "hybrid fires saat pressure aktif");
    require(hot.matches[0].source == IntentSource::Hybrid, "source hybrid");
    require(hot.matches[0].stage == 1, "stage hybrid = 1");

    q.state.set("usage", 10.0f);
    auto cold = r.process(q);
    require(!cold.matches[0].accepted, "hybrid tertutup saat pressure tidak aktif");
}

void test_min_score_gate() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 3,
      "defaults": { "threshold": 0.5, "top_k": 3 },
      "intents": [
        { "key": "greeting", "examples": ["halo", "hai"] },
        { "key": "greet.high",
          "trigger": { "conditions": [
            { "source": "intent", "key": "greeting", "op": "active", "min_score": 0.95 } ] },
          "state_enrichment": { "high": "true" } }
      ]
    })JSON"));

    auto adapter = std::make_shared<MockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build");

    IntentQuery strong; strong.text = "halo";
    auto rs = r.process(strong);
    require(rs.primary_intent == "greeting" && rs.confidence > 0.95f, "skor kuat");
    require(has_state_match(rs, "greet.high"), "min_score terpenuhi");

    IntentQuery weak; weak.text = "halo apa";
    auto rw = r.process(weak);
    require(rw.primary_intent == "greeting", "greeting tetap accepted");
    require(rw.confidence < 0.95f, "skor lebih lemah");
    require(!has_state_match(rw, "greet.high"), "min_score menutup gate");
}

void test_validation_rejects_bad_graphs() {
    auto throws = [](const char* j) {
        try { parse_definitions(j); return false; }
        catch (const std::exception&) { return true; }
    };
    require(throws(R"({"intents":[
        {"key":"a","trigger":{"conditions":[{"source":"intent","key":"b","op":"active"}]}},
        {"key":"b","trigger":{"conditions":[{"source":"intent","key":"a","op":"active"}]}}]})"),
        "siklus harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","trigger":{"conditions":[{"source":"intent","key":"hantu","op":"active"}]}}]})"),
        "referensi tak dikenal harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","examples":["x"],"trigger":{"conditions":[{"source":"intent","key":"a","op":"active"}]}}]})"),
        "referensi diri sendiri harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","examples":["x"]},
        {"key":"b","trigger":{"conditions":[{"source":"intent","key":"a","op":"eq","value":"1"}]}}]})"),
        "op state pada source intent harus ditolak");
    require(throws(R"({"intents":[
        {"key":"a","trigger":{"conditions":[{"key":"k","op":"active"}]}}]})"),
        "op active tanpa source intent harus ditolak");

    // v2 tetap valid
    auto v2 = parse_definitions(R"({"version":2,"intents":[{"key":"a","examples":["x"]}]})");
    require(v2.intents.size() == 1 && v2.intents[0].stage == 0, "v2 kompatibel");
}

void test_state_only_overload_treats_intents_inactive() {
    StateTrigger t;
    t.conditions = { TriggerCondition{"greeting", StateOp::NotActive, "", ConditionSource::Intent, 0.0f} };
    SystemState s;
    require(evaluate_trigger(t, s), "tanpa activation map → not_active true");

    ActivationMap act;
    act["greeting"] = IntentActivation{true, 1.0f};
    require(!evaluate_trigger(t, s, act), "dengan aktivasi → not_active false");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"staged chain & enrichment precedence", test_staged_chain_and_enrichment_precedence},
        {"gate tertutup saat dependensi tidak aktif", test_stage_gates_close_when_dependency_inactive},
        {"not_active fallback", test_not_active_fallback},
        {"hybrid gate dari state intent", test_hybrid_gate_from_state_intent},
        {"min_score gate", test_min_score_gate},
        {"validasi graf (siklus/ref/op)", test_validation_rejects_bad_graphs},
        {"overload state-only", test_state_only_overload_treats_intents_inactive},
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR STAGED TRIGGER TESTS ===\n";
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