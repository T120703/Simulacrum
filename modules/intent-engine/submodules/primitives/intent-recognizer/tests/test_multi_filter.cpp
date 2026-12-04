// Unit test untuk Multi-Filter Tahap 1 (SPOK/Klausa Bahasa Berspasi),
// Kalibrasi Centering, Negative Examples, dan Modulasi Saling Menguatkan/Melemahkan.
#include "intent-recognizer/intent_recognizer.hpp"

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

// MockAdapter dengan anisotropy cone (komponen dimensi 0 selalu tinggi = 1.5)
// untuk meniru similarity floor tinggi (~0.6-0.8) pada model embedding nyata.
class AnisotropicMockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 7; }
    std::string identity_fingerprint() const override { return "aniso-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_) return {};
        std::string t = text;
        for (char& c : t) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        }
        // Dimensi 0: shared cone bias agar cosine mentah kalimat acak > 0.65
        std::vector<float> v = {1.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
        static const std::vector<std::vector<std::string>> kw = {
            {"halo", "hello", "hi"},                          // dim 1: greet
            {"debug", "fix", "perbaiki"},                     // dim 2: action debug
            {"kode", "code", "bug", "error", "main.cpp"},     // dim 3: domain code
            {"tampilkan", "show", "cari", "pesan", "catatan"},// dim 4: domain rag
            {"kabar", "cuaca", "santai"}                      // dim 5: chitchat/bg
        };
        bool any = false;
        for (size_t d = 0; d < kw.size(); ++d) {
            for (const auto& k : kw[d]) {
                if (t.find(k) != std::string::npos) {
                    v[d + 1] += 0.9f;
                    any = true;
                }
            }
        }
        if (!any) v[6] = 0.6f; // noise arah acak
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kV4Json = R"JSON({
  "version": 4,
  "defaults": { "threshold": 0.35, "top_k": 5, "modulation_passes": 1 },
  "preprocessing": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "kemudian", "then", "and then"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "aku", "i", "my"], "strip_from_clause": false },
      { "key": "cue.actor", "value": "assistant", "patterns": ["kamu", "you", "your"], "strip_from_clause": false },
      { "key": "cue.time", "value": "past", "patterns": ["kemarin", "tadi", "yesterday"], "strip_from_clause": true }
    ]
  },
  "calibration": {
    "centering": true,
    "background_examples": ["cuaca cerah hari ini", "apa kabar santai"]
  },
  "intents": [
    {
      "key": "action.greet",
      "role": "action",
      "examples": ["halo", "hello", "hi"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "domain.rag", "min_score": 0.4, "delta": -0.15, "same_clause": true }
      ]
    },
    {
      "key": "action.debug",
      "role": "action",
      "examples": ["debug", "fix this", "perbaiki"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "domain.code", "min_score": 0.3, "delta": 0.20, "same_clause": true }
      ]
    },
    {
      "key": "domain.code",
      "role": "domain",
      "examples": ["kode bug error main.cpp", "code error"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "action.debug", "min_score": 0.3, "delta": 0.25, "same_clause": true },
        { "source": "state", "key": "mode", "op": "eq", "value": "coding", "delta": 0.10 }
      ],
      "state_enrichment": { "code.active": "true" }
    },
    {
      "key": "domain.rag",
      "role": "domain",
      "examples": ["tampilkan pesan saya", "show my notes", "cari catatan"],
      "negative_examples": ["apa kabar santai"],
      "threshold": 0.35,
      "modulators": [
        { "source": "intent", "key": "action.greet", "min_score": 0.4, "delta": -0.40, "same_clause": true }
      ],
      "state_enrichment": { "rag.active": "true" }
    },
    {
      "key": "rag.filter.user",
      "trigger": { "conditions": [
        { "source": "intent", "key": "domain.rag", "op": "active" },
        { "key": "cue.actor", "op": "eq", "value": "user" }
      ] },
      "state_enrichment": { "rag.role_filter": "user" }
    },
    {
      "key": "chat.fallback",
      "trigger": { "conditions": [
        { "source": "intent", "key": "action.greet", "op": "not_active" },
        { "source": "intent", "key": "domain.code", "op": "not_active" },
        { "source": "intent", "key": "domain.rag", "op": "not_active" }
      ] },
      "state_enrichment": { "procedure": "general_chat" }
    }
  ]
})JSON";

void test_preprocessor_clauses_and_cues() {
    auto defs = parse_definitions(kV4Json);
    TextPreprocessor prep(defs.preprocessing);

    // main.cpp tidak terpotong di '.', 'i' tidak cocok di dalam 'ini' atau 'perbaiki',
    // 'kemarin' ter-strip dari clean_text klausa terkait.
    auto clauses = prep.process("Halo, please fix main.cpp lalu tampilkan pesan saya kemarin");
    require(clauses.size() == 4, "harus terpecah menjadi full_text + 3 klausa");
    require(clauses[1].raw_text == "Halo", "klausa 1");
    require(clauses[2].raw_text == "please fix main.cpp", "main.cpp tidak terpecah");
    require(clauses[2].extracted_cues.count("cue.actor") == 0, "kata 'fix'/'main' tidak memicu cue 'i'");
    require(clauses[3].clean_text == "tampilkan pesan saya", "cue 'kemarin' ter-strip");
    require(clauses[3].extracted_cues.at("cue.actor") == "user", "cue actor user");
    require(clauses[3].extracted_cues.at("cue.time") == "past", "cue time past");
}

void test_centering_rejects_noise_and_fires_fallback() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV4Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes v4");

    IntentQuery q;
    q.text = "zzz tidak dikenal sama sekali";
    auto res = r.process(q);
    require(res.ok(), "status ok");
    for (const auto& m : res.matches) {
        require(!m.accepted, "centering harus menolak teks tak dikenal: " + m.key);
    }
    require(res.primary_intent == "chat.fallback", "chat.fallback harus menyala untuk teks tak dikenal");
}

void test_multi_domain_and_same_clause_modulation() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV4Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes");

    // Kalimat majemuk multibahasa: greeting di klausa 1, code di klausa 2, rag di klausa 3
    IntentQuery q;
    q.text = "Halo, please fix main.cpp lalu tampilkan pesan saya kemarin";
    q.state.set("mode", "coding");
    auto res = r.process(q);

    require(res.state.get_bool("intent.has.action.greet"), "greet aktif dari klausa 1");
    require(res.state.get_bool("intent.has.domain.code"), "domain.code aktif dari klausa 2");
    require(res.state.get_bool("intent.has.domain.rag"), "domain.rag aktif dari klausa 3 (tidak tertekan greet klausa 1)");
    require(res.state.get_string("rag.role_filter") == "user", "cue.actor=user mengaktifkan rag.filter.user");
    require(!res.state.get_bool("intent.has.chat.fallback"), "fallback tidak aktif");

    // Pastikan saling menguatkan tercatat di adjustments domain.code
    bool found_code = false;
    for (const auto& m : res.matches) {
        if (m.key == "domain.code") {
            found_code = true;
            require(m.score > m.base_score, "domain.code harus mendapat boost dari action.debug & mode=coding");
            require(!m.adjustments.empty(), "adjustments harus terekam");
        }
    }
    require(found_code, "domain.code ada di matches");
}

void test_persistence_v4_with_centering() {
    const auto tmp = std::filesystem::temp_directory_path() /
        ("intent-v4-proto-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV4Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");

    IntentRecognizer r1(adapter, defs);
    require(r1.build_prototypes(), "build");
    require(r1.save_prototypes(tmp.string()), "save v3 proto.bin");

    IntentRecognizer r2(adapter, defs);
    require(r2.load_prototypes(tmp.string()), "load v3 proto.bin");
    IntentQuery q;
    q.text = "zzz tidak dikenal";
    auto res = r2.process(q);
    require(res.primary_intent == "chat.fallback", "hasil konsisten setelah load center & negative prototypes");

    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

const char* kV5Json = R"JSON({
  "version": 5,
  "phase_0_preprocess": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "then"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "my"], "strip_from_clause": false },
      { "key": "cue.time", "value": "past", "patterns": ["kemarin", "yesterday"], "strip_from_clause": true }
    ]
  },
  "phase_1_classify": {
    "defaults": { "threshold": 0.35, "top_k": 5 },
    "calibration": {
      "centering": true,
      "background_examples": ["cuaca cerah hari ini", "apa kabar santai"]
    },
    "intents": [
      { "key": "action.greet", "role": "action", "examples": ["halo", "hello"] },
      { "key": "action.debug", "role": "action", "examples": ["debug", "fix"] },
      { "key": "domain.code",  "role": "domain", "examples": ["kode bug error main.cpp"] },
      { "key": "domain.rag",   "role": "domain", "examples": ["tampilkan pesan saya", "cari catatan"], "negative_examples": ["apa kabar santai"] }
    ]
  },
  "phase_2_modulate": {
    "passes": 1,
    "rules": [
      { "from": { "source": "intent", "key": "action.debug", "min_score": 0.3 }, "to": "domain.code", "delta": 0.25, "same_clause": true },
      { "from": { "source": "intent", "key": "domain.code",  "min_score": 0.3 }, "to": "action.debug", "delta": 0.20, "same_clause": true },
      { "from": { "source": "intent", "key": "action.greet", "min_score": 0.4 }, "to": ["domain.rag", "domain.code"], "delta": -0.40, "same_clause": true },
      { "from": { "source": "state",  "key": "mode", "op": "eq", "value": "coding" }, "to": "domain.code", "delta": 0.10 }
    ]
  },
  "phase_3_triggers": {
    "gates": [
      {
        "target": "domain.code",
        "match": "all",
        "conditions": [ { "source": "state", "key": "allow_code", "op": "ne", "value": "false" } ]
      }
    ],
    "derived": [
      {
        "key": "rag.filter.user",
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "user" }
        ]
      },
      {
        "key": "chat.fallback",
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "action.greet", "op": "not_active" },
          { "source": "intent", "key": "domain.code",  "op": "not_active" },
          { "source": "intent", "key": "domain.rag",   "op": "not_active" }
        ]
      }
    ]
  },
  "phase_4_enrich": {
    "emit_diagnostics": true,
    "by_intent": {
      "domain.code":     { "code.active": "true" },
      "rag.filter.user": { "rag.role_filter": "user" },
      "chat.fallback":   { "procedure": "general_chat" }
    }
  }
})JSON";

void test_v5_per_phase_config_and_validation() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kV5Json));
    auto adapter = std::make_shared<AnisotropicMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes v5");

    // 1. Multi-clause + gate terbuka
    IntentQuery q;
    q.text = "Halo, fix main.cpp lalu tampilkan pesan saya kemarin";
    q.state.set("mode", "coding");
    auto res = r.process(q);
    require(res.state.get_bool("intent.has.action.greet"), "v5 greet");
    require(res.state.get_bool("code.active"), "v5 domain.code + gate");
    require(res.state.get_string("rag.role_filter") == "user", "v5 derived rag.filter.user");

    // 2. Gate phase_3 menutup domain.code
    IntentQuery q_gated = q;
    q_gated.state.set("allow_code", "false");
    auto res_g = r.process(q_gated);
    require(!res_g.state.get_bool("intent.has.domain.code"), "v5 gate menutup domain.code");

    // 3. Fallback pada teks tak dikenal
    IntentQuery q_unk;
    q_unk.text = "zzz tidak dikenal";
    auto res_u = r.process(q_unk);
    require(res_u.primary_intent == "chat.fallback", "v5 fallback");
    require(res_u.state.get_string("procedure") == "general_chat", "v5 enrich fallback");

    // 4. State-only v5 + emit_diagnostics: false
    auto defs_so = std::make_shared<IntentDefinitionSet>(parse_definitions(R"JSON({
      "version": 5,
      "phase_3_triggers": {
        "derived": [ { "key": "high_ctx", "conditions": [ { "key": "usage", "op": "gt", "value": 80 } ] } ]
      },
      "phase_4_enrich": {
        "emit_diagnostics": false,
        "by_intent": { "high_ctx": { "hint.brevity": "true" } }
      }
    })JSON"));
    IntentRecognizer r_so(nullptr, defs_so);
    IntentQuery q_so; q_so.state.set("usage", 90);
    auto res_so = r_so.process(q_so);
    require(res_so.primary_intent == "high_ctx", "state-only v5");
    require(res_so.state.get_bool("hint.brevity"), "enrich tanpa diagnostics");
    require(!res_so.state.has("intent.primary"), "emit_diagnostics=false menyembunyikan intent.primary");

    // 5. Validasi ketat batas per-phase
    auto throws = [](const char* j) {
        try { parse_definitions(j); return false; }
        catch (const std::exception&) { return true; }
    };
    require(throws(R"({"version":5,"intents":[]})"), "v5 tolak root datar");
    require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"],"trigger":{"conditions":[{"key":"k","op":"exists"}]}}]}})"),
            "v5 tolak trigger di phase_1");
    require(throws(R"({"version":5,"phase_3_triggers":{"gates":[{"target":"hantu","conditions":[{"key":"k","op":"exists"}]}]}})"),
            "v5 tolak gate target tak dikenal");
    require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_2_modulate":{"rules":[{"from":{"source":"intent","key":"a"},"to":"a","delta":0.1}]}})"),
            "v5 tolak self-modulation");
    require(throws(R"({"version":5,"phase_1_classify":{"intents":[{"key":"a","examples":["x"]}]},"phase_4_enrich":{"by_intent":{"hantu":{"x":"1"}}}})"),
            "v5 tolak by_intent tak dikenal");
}

// MockAdapter terkalibrasi tanpa anisotropy untuk menguji attention & multi-question secara deterministik.
class AttentionMockAdapter : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 4; }
    std::string identity_fingerprint() const override { return "attn-mock-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        }
        // dim 0: rag, dim 1: rag-followup, dim 2: code, dim 3: other
        std::vector<float> v(4, 0.0f);
        if (t.find("pesan") != std::string::npos || t.find("jawaban") != std::string::npos ||
            t.find("catatan") != std::string::npos || t.find("katakan") != std::string::npos) {
            v[0] += 1.0f;
        }
        if (t.find("intinya") != std::string::npos) {
            v[0] += 0.35f;
            v[1] += 0.85f;
        }
        if (t.find("fix") != std::string::npos || t.find("bug") != std::string::npos ||
            t.find("main.cpp") != std::string::npos) {
            v[2] += 1.0f;
        }
        if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f) v[3] = 1.0f;
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
private:
    bool ready_ = false;
};

const char* kMultiQuestionV5Json = R"JSON({
  "version": 5,
  "phase_0_preprocess": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "kemudian", "then"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "multi_question": {
      "enabled": true,
      "question_markers": ["apa", "apakah", "bagaimana", "kenapa", "siapa", "what", "how", "why"],
      "split_conjunctions": ["dan", "atau", "and"],
      "strip_leading_conjunctions": ["dan", "atau", "lalu", "and", "then"],
      "evaluate_per_unit": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "aku", "my"], "strip_from_clause": false },
      { "key": "cue.actor", "value": "assistant", "patterns": ["kamu", "anda", "your"], "strip_from_clause": false },
      { "key": "cue.time",  "value": "past", "patterns": ["kemarin", "tadi", "yesterday"], "strip_from_clause": true }
    ]
  },
  "phase_1_classify": {
    "defaults": { "threshold": 0.45, "top_k": 5 },
    "calibration": { "centering": false },
    "clause_attention": {
      "enabled": true,
      "temperature": 0.25,
      "self_weight": 0.65,
      "min_similarity": 0.30,
      "inherit_cues": true,
      "min_cue_attention": 0.40
    },
    "intents": [
      { "key": "domain.rag",  "role": "domain", "examples": ["apa pesan saya", "apa jawaban kamu"] },
      { "key": "domain.code", "role": "domain", "examples": ["fix bug di main.cpp"] }
    ]
  },
  "phase_3_triggers": {
    "derived": [
      {
        "key": "rag.filter.user",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "user" }
        ]
      },
      {
        "key": "rag.filter.assistant",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "assistant" }
        ]
      }
    ]
  },
  "phase_4_enrich": {
    "by_intent": {
      "domain.code":          { "code.active": "true" },
      "rag.filter.user":      { "rag.role_filter": "user" },
      "rag.filter.assistant": { "rag.role_filter": "assistant" }
    }
  }
})JSON";

void test_multi_question_ordered_and_clause_attention() {
    auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(kMultiQuestionV5Json));
    auto adapter = std::make_shared<AttentionMockAdapter>();
    adapter->initialize("");
    IntentRecognizer r(adapter, defs);
    require(r.build_prototypes(), "build prototypes multi-question");

    // 1. Konjungsi "dan" antar-pertanyaan dipecah, "bug dan error" TIDAK dipecah
    {
        IntentQuery q;
        q.text = "Apa yang saya katakan kemarin dan apa jawaban kamu? Lalu fix bug dan error di main.cpp";
        auto res = r.process(q);
        require(res.clause_results.size() == 3, "harus menghasilkan 3 unit klausa berurutan");

        // Urutan 0: pertanyaan user
        require(res.clause_results[0].order == 0 && res.clause_results[0].is_question, "Q1 is_question");
        require(res.clause_results[0].state.get_string("rag.role_filter") == "user", "Q1 filter user");
        require(res.clause_results[0].state.get_string("cue.time") == "past", "Q1 time past");

        // Urutan 1: pertanyaan assistant (cue lokal assistant TIDAK tertimpa user dari Q1!)
        require(res.clause_results[1].order == 1 && res.clause_results[1].is_question, "Q2 is_question");
        require(res.clause_results[1].state.get_string("rag.role_filter") == "assistant", "Q2 filter assistant terisolasi");
        require(res.clause_results[1].state.get_string("cue.time") == "past", "Q2 mewarisi cue.time=past lewat attention");

        // Urutan 2: perintah code ("bug dan error" tidak dipecah; tidak tercemar cue.actor/rag)
        require(res.clause_results[2].order == 2 && !res.clause_results[2].is_question, "U3 bukan pertanyaan");
        require(res.clause_results[2].primary_intent == "domain.code", "U3 domain.code");
        require(res.clause_results[2].state.get_bool("code.active"), "U3 code.active");
        require(!res.clause_results[2].state.has("rag.role_filter"), "U3 tidak tercemar rag.role_filter");
    }

    // 2. Elipsis + Attention: "Ini soal catatan saya kemarin. Apa intinya? Lalu fix main.cpp"
    {
        IntentQuery q;
        q.text = "Ini soal catatan saya kemarin. Apa intinya? Lalu fix main.cpp";
        auto res = r.process(q);
        require(res.clause_results.size() == 3, "3 klausa berurutan");
        // Klausa 1 ("Apa intinya") sendirian skornya di bawah 0.45 (~0.38), namun
        // sparse attention dari Klausa 0 mengangkat skor domain.rag >= 0.45 dan mewariskan cue.actor=user!
        require(res.clause_results[1].primary_intent == "domain.rag", "Q2 terangkat oleh attention Klausa 0");
        require(res.clause_results[1].state.get_string("rag.role_filter") == "user",
                "Q2 mewarisi cue.actor=user dari Klausa 0 via attention");
        require(!res.clause_results[1].attentions.empty(), "attention link tercatat");
        // Klausa 2 ("fix main.cpp") tetap terisolasi oleh sparse gate
        require(res.clause_results[2].primary_intent == "domain.code", "U3 tetap domain.code");
        require(!res.clause_results[2].state.has("rag.role_filter"), "U3 tidak mewarisi cue dari topik berbeda");
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"preprocessor clauses & cues (multibahasa berspasi)", test_preprocessor_clauses_and_cues},
        {"centering menolak noise & menyalakan fallback", test_centering_rejects_noise_and_fires_fallback},
        {"multi-domain + same_clause & saling menguatkan", test_multi_domain_and_same_clause_modulation},
        {"persistensi v4 center & negative prototypes", test_persistence_v4_with_centering},
        {"v5 konfigurasi per-phase & validasi ketat", test_v5_per_phase_config_and_validation},
        {"multi-question berurutan & clause attention", test_multi_question_ordered_and_clause_attention},
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR MULTI-FILTER TESTS ===\n";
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
