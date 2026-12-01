# Panduan Lengkap Penggunaan `intent-injector` untuk Developer

Dokumen ini ditujukan bagi developer yang ingin mengintegrasikan modul `intent-injector` sebagai dependency di aplikasi mereka. Dokumen mencakup setup CMake, konsep arsitektur, seluruh API publik, pola penggunaan umum, hingga best practices dan troubleshooting.

---

## Daftar Isi

1. [Setup & Integrasi CMake](#1-setup--integrasi-cmake)
2. [Arsitektur & Konsep Kunci](#2-arsitektur--konsep-kunci)
3. [Konfigurasi JSON (Skema v5 Per-Phase)](#3-konfigurasi-json-skema-v5-per-phase)
4. [Lifecycle & Thread Safety](#4-lifecycle--thread-safety)
5. [API Utama: IntentRecognizer](#5-api-utama-intentrecognizer)
6. [Embedding Adapter](#6-embedding-adapter)
7. [InstructionInjector (Helper Opsional)](#7-instructioninjector-helper-opsional)
8. [Pola Penggunaan Umum](#8-pola-umum--best-practices)
9. [Error Handling & Status Codes](#9-error-handling--status-codes)
10. [Best Practices](#10-best-practices)
11. [Troubleshooting](#11-troubleshooting)

---

## 1. Setup & Integrasi CMake

### 1.1 Menambahkan sebagai Dependency

`intent-injector` diekspor sebagai target CMake `Simulacrum::IntentInjector` (alias dari library `intent-injector`). Ada dua cara integrasi:

**Opsi A — Submodule di proyek monorepo (disarankan):**

```cmake
# Di CMakeLists.txt root proyek Anda
add_subdirectory(modules/intent-injector)
```

**Opsi B — Standalone build:**

```bash
cd modules/intent-injector
cmake -S . -B build
cmake --build build -j
```

### 1.2 Menghubungkan ke Target Aplikasi Anda

```cmake
add_executable(my_app src/main.cpp)

target_link_libraries(my_app PRIVATE
    Simulacrum::IntentInjector        # intent-injector
    Simulacrum::Engine                # runtime-engine (diperlukan oleh adapter)
    nlohmann_json::nlohmann_json      # untuk parsing definisi JSON
)

target_compile_features(my_app PRIVATE cxx_std_17)
```

### 1.3 Header yang Perlu Di-include

Hanya header di `include/intent-injector/` yang merupakan **API publik stabil**.

```cpp
// Facade utama & tipe data
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/intent_types.hpp"
#include "intent-injector/intent_definition.hpp"

// Adapter embedding (pilih salah satu)
#include "intent-injector/runtime_embedding_adapter.hpp"   // adapter nyata ke runtime-engine
#include "intent-injector/embedding_adapter.hpp"           // antarmuka abstrak (untuk mock/test)

// Helper opsional (caller-side injection)
#include "intent-injector/instruction_injector.hpp"

// Preprocessing (biasanya tidak perlu di-include langsung)
#include "intent-injector/text_preprocessor.hpp"
```

### 1.4 Dependensi

`intent-injector` bergantung pada:
- **`runtime-engine`** (`Simulacrum::Engine`) — untuk `RuntimeEmbeddingAdapter`
- **`nlohmann_json`** — untuk parsing definisi intent JSON
- **C++17** standar

---

## 2. Arsitektur & Konsep Kunci

### 2.1 Namespace

```cpp
namespace simulacrum::intent {
    class IntentRecognizer;       // Facade utama (pipeline 5 fase)
    class IntentClassifier;       // Phase 1: prototype + cosine similarity
    class StateEnricher;          // Phase 4: mengisi SystemState
    class TextPreprocessor;       // Phase 0: pemecahan klausa + cue extraction
    class InstructionInjector;    // Helper opsional caller-side
    class EmbeddingAdapter;       // Antarmuka abstrak embedding
    class RuntimeEmbeddingAdapter; // Implementasi nyata (pinjam Runtime)
    struct IntentDefinitionSet;   // Kumpulan definisi intent + trigger + modulator
    struct IntentQuery;           // Input (teks + state)
    struct IntentResult;          // Output (matches + enriched state)
    struct SystemState;           // Key-value generik dengan akses typed
    enum class StateOp;           // Operator kondisi (eq, ne, gt, exists, active, ...)
}
```

### 2.2 Diagram Arsitektur Pipeline 5 Fase

```text
   IntentQuery (text + base_state)
         │
         ▼
 ┌──────────────────────────────────────────────────────────┐
 │ Phase 0 — Preprocess (TextPreprocessor)                  │
 │  • Pecah klausa (delimiters, connectors, multi_question) │
 │  • Deteksi is_question & strip kata sambung pembuka      │
 │  • Ekstrak cues (mis. cue.actor, cue.time) + clean_text  │
 └──────────────────────────────────────────────────────────┘
         │  [clauses]
         ▼
 ┌──────────────────────────────────────────────────────────┐
 │ Phase 1 — Classify & Calibrate (IntentClassifier)        │
 │  • Satu kali embed_batch() untuk semua clean_text        │
 │  • Mean centering: normalize(v - μ)                      │
 │  • Sparse self-attention antar-klausa unit (opsional)    │
 │  • Skor base = pos_score - max(0, neg_score)             │
 │  • Evaluasi awal state-only trigger stage 0              │
 └──────────────────────────────────────────────────────────┘
         │  [per_clause_scores, base_score, attentions]
         ▼
 ┌──────────────────────────────────────────────────────────┐
 │ Phase 2 — Modulate (Sinkron, Multi-Pass Terbatas)        │
 │  • Aturan saling menguatkan (+) & melemahkan (-)         │
 │  • Membaca snapshot iterasi sebelumnya (aman A <-> B)    │
 │  • Mendukung same_clause, weight, delta, & state source  │
 │  • score = clamp(base_score + total_delta, -1, 1)        │
 └──────────────────────────────────────────────────────────┘
         │  [adjusted_score, adjustments]
         ▼
 ┌──────────────────────────────────────────────────────────┐
 │ Phase 3 — Trigger DAG (Hard Gate & Derived Intents)      │
 │  • Urutan topologis asiklik (stage 0 -> stage 1 -> ...)  │
 │  • gates: menahan intent Phase 1 bila kondisi gagal      │
 │  • derived: menyalakan filter halus & chat.fallback      │
 └──────────────────────────────────────────────────────────┘
         │  [accepted intents]
         ▼
 ┌──────────────────────────────────────────────────────────┐
 │ Phase 4 — Enrich & Output (StateEnricher)                │
 │  • Isi state global (r.state) & matches (top-K)          │
 │  • Jalankan Phase 1–4 per klausa unit (berurutan)        │
 │    dengan isolasi cue lokal + cue inheritance bersyarat  │
 │  • Hasil berurutan tersedia di IntentResult::clause_results │
 └──────────────────────────────────────────────────────────┘
```

### 2.3 Prinsip Desain

1. **Sensor & Decision-Support, BUKAN Actuator** — `IntentRecognizer` tidak mengubah prompt pengguna secara paksa. Ia hanya menghasilkan hasil klasifikasi terstruktur (`IntentResult`) beserta `SystemState` yang telah diperkaya. Aplikasi pemanggil yang memutuskan tindakan selanjutnya (inject instruksi, pilih prosedur, filter RAG, dll).
2. **Hibrida Teks + State** — Maksud tidak hanya berasal dari kalimat pengguna, tetapi juga dari kondisi runtime (mis. `context_usage_percent > 80`, `mode == "coding"`, `turn_count == 0`).
3. **Multi-Intent & Interaksi Antar-Domain** — Satu input dapat mengaktifkan lebih dari satu domain sekaligus, dan antar-intent bisa saling menguatkan maupun melemahkan secara deterministik.
4. **Ketahanan terhadap Anisotropy Model Embedding** — Model embedding dense sering memiliki cosine similarity floor tinggi. `intent-injector` mengatasinya melalui **mean centering**, `background_examples`, dan `negative_examples`.
5. **Dukungan Multi-Question & Multi-Klausa Berurutan** — Satu pesan majemuk dipecah secara struktural, dievaluasi dengan *sparse self-attention* antar-klausa dan isolasi `cue` per unit, lalu dikembalikan secara berurutan di `IntentResult::clause_results`.
6. **Deterministik & Berbiaya Rendah** — Pra-pemrosesan kalimat, modulasi, dan graf trigger berjalan murni di C++ tanpa panggilan LLM tambahan.

---

## 3. Konfigurasi JSON (Skema v5 Per-Phase)

### 3.1 Skema v5 (Disarankan)

Skema `version: 5` memisahkan konfigurasi menjadi 5 blok eksplisit sesuai fase eksekusi. Parser menolak field yang diletakkan di phase yang salah untuk mencegah kesalahan konfigurasi diam-diam.

```json
{
  "version": 5,
  "phase_0_preprocess": {
    "clause_split": {
      "enabled": true,
      "delimiters": [";", ".", "?", "!", "\n", ","],
      "connectors": ["lalu", "kemudian", "terus", "serta", "then", "and then", "also"],
      "min_clause_chars": 2,
      "max_clauses": 6,
      "include_full_text": true
    },
    "multi_question": {
      "enabled": true,
      "question_markers": [
        "apa", "apakah", "siapa", "kapan", "dimana", "kenapa", "mengapa", "bagaimana", "berapa",
        "what", "who", "when", "where", "why", "how", "which", "can", "is", "are"
      ],
      "split_conjunctions": ["dan", "atau", "serta", "and", "or"],
      "strip_leading_conjunctions": ["dan", "atau", "lalu", "kemudian", "terus", "and", "or", "then"],
      "evaluate_per_unit": true
    },
    "cues": [
      { "key": "cue.actor", "value": "user", "patterns": ["saya", "aku", "i", "my", "me"], "strip_from_clause": false },
      { "key": "cue.actor", "value": "assistant", "patterns": ["kamu", "anda", "you", "your"], "strip_from_clause": false },
      { "key": "cue.time", "value": "past", "patterns": ["tadi", "kemarin", "sebelumnya", "yesterday", "earlier"], "strip_from_clause": true }
    ]
  },
  "phase_1_classify": {
    "defaults": { "threshold": 0.35, "top_k": 5 },
    "calibration": {
      "centering": true,
      "background_examples": [
        "hari ini cuaca cerah sekali",
        "what is the weather today",
        "tolong jelaskan sesuatu secara umum"
      ]
    },
    "clause_attention": {
      "enabled": true,
      "temperature": 0.25,
      "self_weight": 0.75,
      "min_similarity": 0.25,
      "inherit_cues": true,
      "min_cue_attention": 0.40
    },
    "intents": [
      { "key": "action.greet", "role": "action", "examples": ["halo", "hello", "hi"] },
      { "key": "action.debug", "role": "action", "examples": ["debug", "fix this", "perbaiki"] },
      { "key": "domain.code",  "role": "domain", "examples": ["kode bug error main.cpp", "compile error"] },
      {
        "key": "domain.rag",
        "role": "domain",
        "examples": ["apa yang saya katakan", "tampilkan pesan saya", "apa jawaban kamu"],
        "negative_examples": ["apa kabar santai", "cuaca cerah hari ini"]
      }
    ]
  },
  "phase_2_modulate": {
    "passes": 1,
    "rules": [
      { "from": { "source": "intent", "key": "action.debug", "min_score": 0.30 }, "to": "domain.code", "delta": 0.25, "same_clause": true },
      { "from": { "source": "intent", "key": "domain.code",  "min_score": 0.30 }, "to": "action.debug", "delta": 0.20, "same_clause": true },
      { "from": { "source": "intent", "key": "action.greet", "min_score": 0.40 }, "to": ["domain.rag", "domain.code"], "delta": -0.40, "same_clause": true },
      { "from": { "source": "state",  "key": "mode", "op": "eq", "value": "coding" }, "to": "domain.code", "delta": 0.10 }
    ]
  },
  "phase_3_triggers": {
    "gates": [
      {
        "target": "domain.code",
        "match": "all",
        "conditions": [
          { "source": "state", "key": "mode", "op": "ne", "value": "readonly" }
        ]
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
      "domain.code":     { "code.active": "true", "procedure": "debug_protocol" },
      "domain.rag":      { "rag.active": "true",  "intent.domain": "rag" },
      "rag.filter.user": { "rag.role_filter": "user" },
      "chat.fallback":   { "procedure": "general_chat" }
    }
  }
}
```

### 3.2 Aturan Validasi Penting per Phase (v5)

| Phase | Larangan |
|-------|----------|
| `phase_0_preprocess` | Tidak boleh berisi `intents`, `calibration`, `rules`, `gates`, `derived`, atau `by_intent` |
| `phase_1_classify` | Setiap item `intents[]` wajib punya `examples` dan dilarang berisi `trigger`, `modulators`, atau `state_enrichment` |
| `phase_2_modulate` | `passes` di `[1, 5]`. Target `to` wajib intent Phase 1 dan tidak boleh self-reference. Sumber `state` tidak mendukung `same_clause`/`weight` |
| `phase_3_triggers` | `gates[].target` wajib intent Phase 1 (maksimal 1 gate per target). Seluruh graf trigger wajib **asiklik** |
| `phase_4_enrich` | Setiap key di `by_intent` wajib sudah terdefinisi di Phase 1 atau Phase 3 `derived` |

### 3.3 Kompatibilitas Mundur (v2, v3, v4)

Skema datar lama (`version: 2`, `3`, `4`) tetap didukung penuh. Parser akan mengonversi ke struktur internal yang sama.

### 3.4 Operator Kondisi State (`StateOp`)

Digunakan di `trigger.conditions` dan `phase_2_modulate.rules[].from`:

| Operator | Keterangan |
|----------|------------|
| `exists`, `not_exists` | Cek keberadaan key di state |
| `eq`, `ne` | Sama dengan / tidak sama dengan |
| `gt`, `ge`/`gte`, `lt`, `le`/`lte` | Perbandingan numerik (parsing aman dari `LC_NUMERIC` locale) |
| `contains` | Substring match |
| `active`, `not_active` | Khusus `source: "intent"` — cek aktivasi intent lain |

---

## 4. Lifecycle & Thread Safety

### 4.1 Pola Inisialisasi Standar

```cpp
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum;

int main() {
    // 1. Siapkan Runtime (satu instance untuk seluruh aplikasi)
    engine::Runtime runtime;
    runtime.configure_engine(engine::EngineConfig{});

    // 2. Buat adapter embedding (meminjam Runtime, non-owning)
    auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
    if (!adapter->initialize("config/embedding.json")) {
        std::cerr << "Gagal initialize embedding adapter\n";
        return 1;
    }

    // 3. Muat definisi intent dari JSON
    auto defs = std::make_shared<intent::IntentDefinitionSet>(
        intent::load_definitions_from_json("config/intents.v5.json"));

    // 4. Buat recognizer
    intent::IntentRecognizer recognizer(adapter, defs);

    // 5. Bangun prototype (sekali di startup)
    if (!recognizer.build_prototypes()) {
        std::cerr << "Gagal membangun prototype\n";
        return 1;
    }

    // 6. (Opsional) Simpan ke cache agar startup berikutnya cepat
    recognizer.save_prototypes("cache/intent_proto.bin");

    // ... gunakan recognizer ...

    return 0;
}
```

### 4.2 Pemulihan dari Cache Prototype

```cpp
// Muat dari cache; bila gagal (fingerprint/embedding berubah), bangun ulang
if (!recognizer.load_prototypes("cache/intent_proto.bin")) {
    if (!recognizer.build_prototypes()) {
        // tangani error
    }
    recognizer.save_prototypes("cache/intent_proto.bin");
}
```

Cache otomatis ditolak bila:
- `identity_fingerprint()` adapter berubah (model embedding berbeda)
- Hash definisi intent berubah (`examples`, `negative_examples`, `centering`, `background_examples`)
- Dimensi vektor tidak cocok
- Ada nilai `NaN`/`Inf` dalam prototype

### 4.3 Thread Safety

- **`IntentRecognizer`** aman dipanggil dari banyak thread secara bersamaan setelah `build_prototypes()` selesai.
- **`RuntimeEmbeddingAdapter`** memakai `shared_mutex` internal — `initialize()` eksklusif, `embed()`/`embed_batch()` boleh paralel.
- **`InstructionInjector`** tidak memiliki state internal setelah konfigurasi — aman dipakai dari banyak thread.

### 4.4 Mode Tanpa Adapter (State-Only)

```cpp
// Adapter boleh nullptr → hanya state-only intents yang aktif
intent::IntentRecognizer recognizer(nullptr, defs);

intent::IntentQuery q;
q.state.set("context_usage_percent", 95.0f);
auto res = recognizer.process(q);
// res.primary_intent bisa "context_pressure" (dari trigger state-only)
```

---

## 5. API Utama: IntentRecognizer

### 5.1 Memproses Query (Teks + State)

```cpp
intent::IntentQuery query;
query.text = "Apa yang saya katakan kemarin dan apa jawaban kamu? Lalu fix main.cpp";
query.state.set("mode", "coding");
query.state.set("context_usage_percent", 45.0f);
query.state.set("turn_count", 12);

intent::IntentResult res = recognizer.process(query);

if (!res.ok()) {
    std::cerr << "Error: " << res.error_message << "\n";
    return;
}

// 1. Agregasi global
std::cout << "Primary intent : " << res.primary_intent << "\n";
std::cout << "Confidence     : " << res.confidence << "\n";
std::cout << "Mode           : " << res.mode << "\n"; // "text" | "state" | "hybrid"
std::cout << "Max stage      : " << res.max_stage << "\n";

// 2. Matches (intent teks/hybrid top-K)
for (const auto& m : res.matches) {
    std::cout << "  [" << m.key << "] score=" << m.score
              << " accepted=" << m.accepted
              << " source=" << intent::intent_source_name(m.source) << "\n";
}

// 3. State matches (trigger fires)
for (const auto& m : res.state_matches) {
    std::cout << "  [state] " << m.key << " stage=" << m.stage << "\n";
}

// 4. Enriched state (siap dipakai caller)
for (const auto& [k, v] : res.state.data) {
    std::cout << "  " << k << " = " << v << "\n";
}
```

### 5.2 Multi-Question Berurutan (Per-Klausa)

```cpp
// Iterasi hasil per klausa secara berurutan
for (const auto& unit : res.clause_results) {
    std::cout << "[" << unit.order << "] "
              << (unit.is_question ? "[Q] " : "[CMD] ")
              << "clean=\"" << unit.clean_text << "\" -> "
              << unit.primary_intent << " (" << unit.confidence << ")";

    if (unit.state.has("rag.role_filter")) {
        std::cout << " | rag.role_filter=" << unit.state.get_string("rag.role_filter");
    }
    std::cout << "\n";
}
```

### 5.3 Akses Komponen Internal

```cpp
// Untuk custom enricher, diagnostik, dll
recognizer.classifier().prototype_count();
recognizer.classifier().has_prototypes();

// Custom enricher (berjalan SETELAH default)
recognizer.enricher().set_enricher(
    [](const std::vector<intent::IntentMatch>& accepted,
       const intent::SystemState& base,
       intent::SystemState& out) {
        // modifikasi out sesuai kebutuhan
    });

// Matikan default enricher (hanya custom yang berjalan)
recognizer.enricher().set_default_enabled(false);

// Konfigurasi runtime
recognizer.set_enabled(false);     // nonaktifkan sementara
recognizer.set_top_k(10);          // override top-K
```

### 5.4 SystemState: Akses Typed

```cpp
intent::SystemState state;
state.set("turn_count", 12);
state.set("context_usage_percent", 91.0f);
state.set("mode", "coding");
state.set("hint.brevity", true);

int    tc   = state.get_int("turn_count", 0);            // 12
float  cup  = state.get_float("context_usage_percent");   // 91.0
bool   br   = state.get_bool("hint.brevity");             // true
std::string mode = state.get_string("mode", "chat");      // "coding"
bool   has  = state.has("missing_key");                   // false
```

---

## 6. Embedding Adapter

### 6.1 RuntimeEmbeddingAdapter (Nyata)

Adapter bawaan yang meminjam `engine::Runtime` (non-owning). Thread-safe setelah `initialize()`.

```cpp
auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
if (!adapter->initialize("config/embedding.json")) {
    // tangani error
}

std::cout << "Fingerprint: " << adapter->identity_fingerprint() << "\n";
std::cout << "Dimension  : " << adapter->dimension() << "\n";

auto vec = adapter->embed("teks untuk di-embed");
auto batch = adapter->embed_batch({"teks 1", "teks 2", "teks 3"});
```

### 6.2 Mock Adapter (untuk Unit Test)

```cpp
class MockAdapter : public intent::EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int  dimension() const override { return 6; }
    std::string identity_fingerprint() const override { return "mock-v1"; }
    std::vector<float> embed(const std::string& text) override {
        // implementasi deterministik berbasis keyword
        std::vector<float> v(6, 0.05f);
        // ...
        return v;
    }
private:
    bool ready_ = false;
};
```

---

## 7. InstructionInjector (Helper Opsional)

### 7.1 Konsep

`InstructionInjector` adalah helper **opsional** di sisi caller untuk menyuntikkan teks instruksi berdasarkan `SystemState`. `IntentRecognizer` **tidak** memanggil injector secara otomatis — caller yang memutuskan kapan memakainya.

### 7.2 Contoh Penggunaan

```cpp
#include "intent-injector/instruction_injector.hpp"

intent::InstructionInjector injector;

// Konfigurasi opsional
intent::InjectionConfig cfg;
cfg.position = intent::InjectionPosition::Prefix;
cfg.max_instruction_chars = 500;
cfg.max_active_rules = 4;
cfg.separator = "\n";
cfg.default_open_tag = "[INSTRUKSI]";
injector.set_config(cfg);

// Daftarkan aturan
injector.register_rule({
    "rag_filter",
    [](const intent::SystemState& s) { return s.has("rag.role_filter"); },
    [](const intent::SystemState& s) {
        return "Filter memori: role=" + s.get_string("rag.role_filter");
    },
    100, "prefix", "[FILTER]", ""
});

injector.register_rule({
    "brevity",
    [](const intent::SystemState& s) { return s.get_bool("hint.brevity"); },
    [](const intent::SystemState&) { return "Context hampir penuh. Jawab singkat."; },
    90, "prefix", "", ""
});

// Pakai setelah process()
auto res = recognizer.process(query);
std::string final_prompt = injector.inject(query.text, res.state);

// Versi detail (untuk audit/debug)
auto detailed = injector.inject_detailed(query.text, res.state);
std::cout << "Applied rules: ";
for (const auto& r : detailed.applied_rules) std::cout << r << " ";
std::cout << "\n";
```

### 7.3 Posisi Injeksi

| Posisi | Perilaku |
|--------|----------|
| `Prefix` | Teks instruksi di depan input user |
| `Suffix` | Teks instruksi di belakang input user |
| `Wrap` | Prefix + input + suffix |
| `Replace` | Ganti seluruh input dengan instruksi |
| `Custom` | Template kustom dengan placeholder `{instructions_prefix}`, `{instructions_suffix}`, `{user_input}` |

---

## 8. Pola Umum & Best Practices

### 8.1 Startup dengan Cache Prototype

```cpp
class IntentService {
    engine::Runtime runtime_;
    std::shared_ptr<intent::RuntimeEmbeddingAdapter> adapter_;
    std::shared_ptr<intent::IntentRecognizer> recognizer_;
public:
    bool initialize(const std::string& embed_cfg,
                    const std::string& intents_json,
                    const std::string& proto_cache) {
        runtime_.configure_engine(engine::EngineConfig{});
        adapter_ = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime_);
        if (!adapter_->initialize(embed_cfg)) return false;

        auto defs = std::make_shared<intent::IntentDefinitionSet>(
            intent::load_definitions_from_json(intents_json));
        recognizer_ = std::make_shared<intent::IntentRecognizer>(adapter_, defs);

        if (!recognizer_->load_prototypes(proto_cache)) {
            if (!recognizer_->build_prototypes()) return false;
            recognizer_->save_prototypes(proto_cache);
        }
        return true;
    }
};
```

### 8.2 Integrasi dengan LAM Core / Router Konteks

```cpp
// Di handler pesan user
intent::IntentQuery q;
q.text = user_input;
q.state.set("turn_count", turn_counter);
q.state.set("context_usage_percent", context_pct);
q.state.set("has_warm_topic", focus.has_warm_topic());

auto res = recognizer.process(q);

// Router berdasarkan primary intent
if (res.state.get_bool("memory.suppress")) {
    // Basa-basi → skip recall
    return handle_chitchat(user_input);
}
if (res.state.get_bool("memory.remember")) {
    // Perintah eksplisit [!INGAT]
    return handle_remember(user_input);
}
if (res.state.has("rag.role_filter")) {
    // RAG dengan filter role
    std::string role = res.state.get_string("rag.role_filter");
    return handle_rag(user_input, role);
}
// Default: chat biasa
return handle_chat(user_input, res.state);
```

### 8.3 Multi-Question dengan Isolasi Cue

```cpp
// Input: "Apa pesan saya kemarin dan apa jawaban kamu? Lalu fix main.cpp"
// Akan dipecah menjadi 3 klausa:
//   [0] "Apa pesan saya kemarin"              → rag.filter.user
//   [1] "apa jawaban kamu"                    → rag.filter.assistant
//   [2] "fix main.cpp"                        → domain.code
// Cue "kemarin" di klausa 0 TIDAK bocor ke klausa 2

intent::IntentQuery q;
q.text = user_input;
auto res = recognizer.process(q);

for (const auto& unit : res.clause_results) {
    // Tiap unit punya state sendiri yang terisolasi
    if (unit.state.has("rag.role_filter")) {
        process_rag(unit.clean_text, unit.state.get_string("rag.role_filter"));
    }
    if (unit.state.get_bool("code.active")) {
        process_code(unit.clean_text);
    }
}
```

### 8.4 Hybrid Gate (Teks + State)

```json
{
  "key": "code.debug",
  "examples": ["debug kode ini", "perbaiki bug"],
  "trigger": {
    "conditions": [
      { "source": "state", "key": "mode", "op": "eq", "value": "code" }
    ]
  }
}
```

Intent hanya aktif bila **skor teks cukup tinggi** DAN **state `mode == "code"`**.

### 8.5 Staged Trigger (Filter Bertahap)

```json
{
  "key": "filter.user",
  "trigger": {
    "conditions": [
      { "source": "intent", "key": "domain.rag", "op": "active" },
      { "source": "state",  "key": "role", "op": "eq", "value": "user" }
    ]
  }
},
{
  "key": "filter.user.strict",
  "trigger": {
    "conditions": [
      { "source": "intent", "key": "filter.user", "op": "active" },
      { "source": "state",  "key": "strict", "op": "eq", "value": "true" }
    ]
  }
}
```

`filter.user.strict` hanya fires bila `filter.user` sudah aktif (stage 1) DAN `strict == true` (stage 2).

### 8.6 Modulasi Saling Menguatkan/Melemahkan

```json
"phase_2_modulate": {
  "passes": 1,
  "rules": [
    { "from": { "source": "intent", "key": "action.debug", "min_score": 0.30 },
      "to": "domain.code", "delta": 0.25, "same_clause": true },
    { "from": { "source": "intent", "key": "action.greet", "min_score": 0.40 },
      "to": ["domain.rag", "domain.code"], "delta": -0.40, "same_clause": true }
  ]
}
```

- `action.debug` aktif → `domain.code` mendapat boost +0.25 (hanya di klausa yang sama)
- `action.greet` aktif → `domain.rag` dan `domain.code` ditekan -0.40 (anti false-positive pada sapaan)

---

## 9. Error Handling & Status Codes

### 9.1 Memeriksa Hasil

```cpp
auto res = recognizer.process(query);
if (!res.ok()) {
    std::cerr << "Status: " << intent::intent_status_name(res.status) << "\n";
    std::cerr << "Pesan : " << res.error_message << "\n";
    return;
}
```

### 9.2 Daftar Status Code

| Status | Keterangan |
|--------|------------|
| `Success` | Proses berhasil |
| `Disabled` | Recognizer dinonaktifkan via `set_enabled(false)` |
| `NotReady` | Adapter embedding belum siap / prototype belum dibangun |
| `EmbeddingFailed` | Embedding query gagal (model error) |
| `Error` | Error internal (mis. definisi JSON tidak valid) |

### 9.3 Error saat Parse Definisi

`parse_definitions()` dan `load_definitions_from_json()` melempar `std::runtime_error` bila:
- Key intent duplikat
- Referensi intent tak dikenal di trigger/modulator
- Dependensi siklik (trigger DAG)
- Field diletakkan di phase yang salah (v5)
- Parameter numerik di luar rentang valid

```cpp
try {
    auto defs = intent::load_definitions_from_json("config/intents.json");
} catch (const std::exception& e) {
    std::cerr << "Config error: " << e.what() << "\n";
}
```

---

## 10. Best Practices

### 10.1 Kalibrasi Threshold

- **Threshold default 0.35** cocok untuk model embedding modern (EmbeddingGemma 2, Qwen3-Embedding) dengan centering aktif.
- Untuk model dengan anisotropy tinggi, naikkan ke **0.45–0.55**.
- Untuk intent kritis (mis. `mem.remember`), set threshold eksplisit lebih tinggi di definisi intent.

### 10.2 Negative Examples

Selalu sediakan `negative_examples` untuk intent yang sering tertukar dengan basa-basi:

```json
{
  "key": "domain.rag",
  "examples": ["apa yang saya katakan", "tampilkan pesan saya"],
  "negative_examples": ["apa kabar santai", "cuaca cerah hari ini"]
}
```

### 10.3 Background Examples untuk Centering

Pilih kalimat **netral** yang tidak mengandung kata kunci intent apa pun:

```json
"background_examples": [
  "hari ini cuaca cukup cerah dan tenang",
  "meja dan kursi tertata rapi di ruangan",
  "jadwal perjalanan kereta berangkat tepat waktu"
]
```

### 10.4 Cue Extraction

Gunakan `strip_from_clause: true` untuk cue yang tidak perlu ikut di-embed (mis. waktu):

```json
{ "key": "cue.time", "value": "past",
  "patterns": ["kemarin", "tadi", "yesterday"],
  "strip_from_clause": true }
```

Cue actor (`saya`/`kamu`) biasanya **tidak** di-strip agar embedding tetap menangkap konteks.

### 10.5 Clause Attention untuk Ellipsis

Untuk kalimat tindak lanjut singkat (mis. `"Apa intinya?"` setelah `"Ini catatan saya"`), atur `min_similarity` lebih rendah (0.20–0.30) agar attention bisa mengangkat skor.

### 10.6 Emit Diagnostics

Set `emit_diagnostics: true` (default) untuk mendapatkan key diagnostik di `SystemState`:
- `intent.primary`
- `intent.confidence`
- `intent.count`
- `intent.source`
- `intent.has.<key>` untuk setiap intent aktif

Matikan hanya jika Anda ingin `SystemState` bersih dari metadata intent.

---

## 11. Troubleshooting

### 11.1 Semua Intent Ditolak (Skor di Bawah Threshold)

**Gejala:** `res.matches` kosong atau semua `accepted = false`.

**Penyebab umum:**
- Threshold terlalu tinggi untuk model embedding yang dipakai
- Centering tidak aktif pada model dengan anisotropy tinggi
- `background_examples` terlalu mirip dengan intent tertentu

**Solusi:**
```json
"phase_1_classify": {
  "defaults": { "threshold": 0.30 },
  "calibration": { "centering": true }
}
```

### 11.2 False Positive pada Basa-Basi

**Gejala:** Intent `domain.rag` atau `domain.code` aktif pada sapaan seperti `"halo apa kabar"`.

**Penyebab:**
- Tidak ada `negative_examples`
- Modulasi penekan dari `action.greet` tidak dikonfigurasi

**Solusi:**
```json
{
  "key": "domain.rag",
  "negative_examples": ["halo apa kabar", "cuaca cerah hari ini"]
}
```

Dan di `phase_2_modulate`:
```json
{ "from": { "source": "intent", "key": "action.greet", "min_score": 0.40 },
  "to": ["domain.rag", "domain.code"], "delta": -0.40, "same_clause": true }
```

### 11.3 Cache Prototype Selalu Invalid

**Gejala:** `load_prototypes()` selalu return `false`.

**Penyebab:**
- Model embedding berubah (fingerprint berbeda)
- Definisi intent berubah (examples/negative_examples)
- File cache korup

**Solusi:**
- Hapus file cache lama dan biarkan `build_prototypes()` membangun ulang
- Pastikan `identity_fingerprint()` adapter stabil antar startup

### 11.4 Multi-Question Tidak Terpecah

**Gejala:** `"Apa pesan saya dan apa jawaban kamu?"` tetap jadi 1 klausa.

**Penyebab:**
- `multi_question.enabled: false`
- `question_markers` tidak mengandung kata tanya yang dipakai
- `split_conjunctions` tidak mengandung `"dan"`/`"atau"`

**Solusi:**
```json
"multi_question": {
  "enabled": true,
  "question_markers": ["apa", "apakah", "bagaimana", "kenapa"],
  "split_conjunctions": ["dan", "atau"]
}
```

### 11.5 Cue Bocor Antar-Klausa

**Gejala:** `cue.actor=user` dari klausa 1 muncul di klausa 2 yang seharusnya `cue.actor=assistant`.

**Penyebab:**
- `inherit_cues: true` dengan `min_cue_attention` terlalu rendah
- Attention antar-klausa terlalu kuat (topik sangat mirip)

**Solusi:**
- Naikkan `min_cue_attention` ke 0.50–0.60
- Atau matikan `inherit_cues: false` jika isolasi penuh lebih penting

### 11.6 Trigger DAG Siklik

**Gejala:** `parse_definitions()` melempar `"dependensi intent siklik"`.

**Penyebab:** Intent A trigger bergantung pada B, B bergantung pada A.

**Solusi:** Redesain graf trigger agar asiklik. Gunakan `stage` untuk memahami urutan evaluasi.

### 11.7 Self-Modulation Ditolak

**Gejala:** Parser menolak rule `from.intent = X` ke `to = X`.

**Penyebab:** Intent tidak boleh memodulasi dirinya sendiri.

**Solusi:** Hapus rule self-reference atau gunakan intent perantara.

### 11.8 JSON Parse Error pada Angka Desimal

**Gejala:** `temperature: 0.6` terbaca sebagai `0` di locale tertentu.

**Penyebab:** Parser internal memakai `std::locale::classic()` sehingga aman, tetapi jika Anda memakai parser eksternal, pastikan `LC_NUMERIC` tidak memakai koma sebagai pemisah desimal.

**Solusi:** Parser bawaan `intent-injector` sudah aman dari masalah ini.

### 11.9 Embedding Gagal di Runtime

**Gejala:** `res.status == IntentStatus::EmbeddingFailed`.

**Penyebab:**
- Model embedding belum dimuat di `Runtime`
- Config path salah
- Teks input terlalu panjang untuk `n_batch`

**Solusi:**
- Panggil `runtime.preload({"config/embedding.json"})` di startup
- Periksa `adapter->ready()` sebelum `process()`

### 11.10 Performa Lambat pada Startup

**Gejala:** `build_prototypes()` memakan waktu lama.

**Penyebab:** Banyak intent dengan banyak examples, embedding batch besar.

**Solusi:**
- Gunakan cache prototype (`save_prototypes` / `load_prototypes`)
- Kurangi jumlah examples per intent (5–10 sudah cukup)
- Panggil `build_prototypes()` di background thread saat startup

---

## Ringkasan Cepat

```cpp
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum;

int main() {
    // 1. Setup Runtime + Adapter
    engine::Runtime runtime;
    runtime.configure_engine(engine::EngineConfig{});
    auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
    adapter->initialize("config/embedding.json");

    // 2. Load definisi + recognizer
    auto defs = std::make_shared<intent::IntentDefinitionSet>(
        intent::load_definitions_from_json("config/intents.v5.json"));
    intent::IntentRecognizer recognizer(adapter, defs);

    // 3. Cache prototype
    if (!recognizer.load_prototypes("cache/proto.bin")) {
        recognizer.build_prototypes();
        recognizer.save_prototypes("cache/proto.bin");
    }

    // 4. Process query
    intent::IntentQuery q;
    q.text = "Tolong ingat saya suka kopi hitam";
    q.state.set("turn_count", 5);
    auto res = recognizer.process(q);

    if (res.ok()) {
        std::cout << "Primary: " << res.primary_intent << "\n";
        std::cout << "Confidence: " << res.confidence << "\n";
        for (const auto& [k, v] : res.state.data) {
            std::cout << "  " << k << " = " << v << "\n";
        }
    }

    return 0;
}
```

---

## Referensi Lebih Lanjut

- **`docs/intent-injector.md`** — Dokumentasi arsitektur internal lengkap (untuk kontributor)
- **`examples/intents.v5.json`** — Contoh konfigurasi v5 yang bisa dijalankan
- **`examples/demo.cpp`** — Demo standalone dengan `InstructionInjector`
- **`tests/test_main.cpp`** — Unit test dengan mock adapter (tanpa model nyata)
- **`tests/test_multi_filter.cpp`** — Unit test centering, negative examples, modulasi
- **`tests/test_staged_triggers.cpp`** — Unit test graf trigger bertahap
- **`tests/test_integration.cpp`** — Uji end-to-end dengan model GGUF nyata (auto-SKIP bila model tidak ada; set `LLAMA_SEED_EMBED_MODEL=/path/model.gguf` untuk menjalankan)

---

Dokumen ini mencakup seluruh API publik `intent-injector` dari perspektif consumer. Untuk pertanyaan spesifik atau bug, silakan merujuk ke test suite atau dokumentasi arsitektur internal.
