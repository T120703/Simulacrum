This file is a merged representation of a subset of the codebase, containing files not matching ignore patterns, combined into a single document by Repomix.

# File Summary

## Purpose
This file contains a packed representation of a subset of the repository's contents that is considered the most important context.
It is designed to be easily consumable by AI systems for analysis, code review,
or other automated processes.

## File Format
The content is organized as follows:
1. This summary section
2. Repository information
3. Directory structure
4. Repository files (if enabled)
5. Multiple file entries, each consisting of:
  a. A header with the file path (## File: path/to/file)
  b. The full contents of the file in a code block

## Usage Guidelines
- This file should be treated as read-only. Any changes should be made to the
  original repository files, not this packed version.
- When processing this file, use the file path to distinguish
  between different files in the repository.
- Be aware that this file may contain sensitive information. Handle it with
  the same level of security as you would the original repository.

## Notes
- Some files may have been excluded based on .gitignore rules and Repomix's configuration
- Binary files are not included in this packed representation. Please refer to the Repository Structure section for a complete list of file paths, including binary files
- Files matching these patterns are excluded: third-party/**, build/**, .git/, .kilo/, legacy/
- Files matching patterns in .gitignore are excluded
- Files matching default ignore patterns are excluded
- Files are sorted by Git change count (files with more changes are at the bottom)

# Directory Structure
````
docs/
  intent-injector.md
examples/
  demo.cpp
  intents.json
  intents.v5.json
include/
  intent-injector/
    embedding_adapter.hpp
    instruction_injector.hpp
    intent_classifier.hpp
    intent_definition.hpp
    intent_recognizer.hpp
    intent_types.hpp
    runtime_embedding_adapter.hpp
    state_enricher.hpp
    text_preprocessor.hpp
src/
  instruction_injector.cpp
  intent_classifier.cpp
  intent_definition.cpp
  intent_recognizer.cpp
  runtime_embedding_adapter.cpp
  state_enricher.cpp
  text_preprocessor.cpp
tests/
  test_integration.cpp
  test_main.cpp
  test_multi_filter.cpp
  test_staged_triggers.cpp
CMakeLists.txt
````

# Files

## File: docs/intent-injector.md
````markdown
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
````

## File: examples/demo.cpp
````cpp
// Contoh pemakaian standalone: klasifikasi teks + state, lalu caller
// memutuskan sendiri apakah memakai InstructionInjector.
//
// Usage:
//   intent-injector-demo <embedding.json> [intents.json] [teks]
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "intent-injector/instruction_injector.hpp"
#include "runtime-engine/runtime.hpp"

#include <iostream>

using namespace simulacrum;

static void print_result(const intent::IntentResult& r) {
    std::cout << "  status=" << intent::intent_status_name(r.status)
              << " mode=" << r.mode
              << " primary=" << (r.primary_intent.empty() ? "-" : r.primary_intent)
              << " confidence=" << r.confidence
              << " (" << r.elapsed_ms << " ms)\n";
    for (const auto& m : r.matches) {
        std::cout << "    [text ] " << m.key << " score=" << m.score
                  << " thr=" << m.threshold
                  << (m.accepted ? " ACCEPTED" : " rejected")
                  << " src=" << intent::intent_source_name(m.source) << "\n";
    }
    for (const auto& m : r.state_matches) {
        std::cout << "    [state] " << m.key << " (trigger fires)\n";
    }
    std::cout << "  enriched state:\n";
    for (const auto& [k, v] : r.state.data) {
        std::cout << "    " << k << " = " << v << "\n";
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: intent-injector-demo <embedding.json> [intents.json] [teks]\n";
        return 1;
    }
    const std::string emb_config  = argv[1];
    const std::string defs_path   = argc > 2 ? argv[2] : "examples/intents.json";
    const std::string user_text   = argc > 3 ? argv[3] : "ulangi jawabanmu tentang AI";

    try {
        engine::Runtime runtime;
        runtime.configure_engine(engine::EngineConfig{});

        auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
        if (!adapter->initialize(emb_config)) {
            std::cerr << "Gagal initialize embedding adapter (cek embedding.json & model)\n";
            return 1;
        }
        std::cout << "Embedding identity: " << adapter->identity_fingerprint() << "\n\n";

        auto defs = std::make_shared<intent::IntentDefinitionSet>(
            intent::load_definitions_from_json(defs_path));

        intent::IntentRecognizer recognizer(adapter, defs);
        if (!recognizer.build_prototypes()) {
            std::cerr << "Gagal membangun prototype\n";
            return 1;
        }

        // [A] Query hybrid: teks + state sistem
        intent::IntentQuery q;
        q.text = user_text;
        q.state.set("turn_count", 12);
        q.state.set("mode", "chat");
        q.state.set("context_usage_percent", 91.0f);

        std::cout << "[A] Query: \"" << user_text << "\" + state sistem\n";
        auto result = recognizer.process(q);
        print_result(result);

        // [B] Caller memutuskan tindakan: helper injector opsional
        intent::InstructionInjector injector;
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
        std::cout << "\n[B] Teks setelah injector (keputusan caller):\n  "
                  << injector.inject(user_text, result.state) << "\n";

        // [C] State-only: tanpa teks sama sekali
        intent::IntentQuery sq;
        sq.state.set("context_usage_percent", 95.0f);
        std::cout << "\n[C] State-only query (tanpa teks):\n";
        print_result(recognizer.process(sq));

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[Fatal] " << e.what() << "\n";
        return 1;
    }
}
````

## File: examples/intents.json
````json
{
  "version": 3,
  "defaults": { "threshold": 0.6, "top_k": 5 },
  "intents": [
    {
      "key": "rag.user_query",
      "examples": [
        "apa yang saya katakan", "tampilkan pesan saya", "ingat kata-kata saya",
        "saya tadi bilang apa", "ulang perkataan saya", "apa pertanyaan saya"
      ],
      "threshold": 0.55,
      "metadata": { "domain": "rag" },
      "state_enrichment": { "rag.role_filter": "any", "intent.domain": "rag" }
    },
    {
      "key": "rag.assistant_response",
      "examples": [
        "apa jawaban kamu", "tampilkan responsmu", "ulangi jawabanmu",
        "kamu bilang apa tadi", "jelaskan lagi jawabanmu", "apa yang kamu jawab"
      ],
      "threshold": 0.55,
      "metadata": { "domain": "rag" },
      "state_enrichment": { "rag.role_filter": "any", "intent.domain": "rag" }
    },

    {
      "key": "rag.filter.user",
      "trigger": {
        "conditions": [
          { "source": "intent", "key": "rag.user_query", "op": "active", "min_score": 0.55 }
        ]
      },
      "state_enrichment": { "rag.role_filter": "user" }
    },
    {
      "key": "rag.filter.assistant",
      "trigger": {
        "conditions": [
          { "source": "intent", "key": "rag.assistant_response", "op": "active", "min_score": 0.55 }
        ]
      },
      "state_enrichment": { "rag.role_filter": "assistant" }
    },
    {
      "key": "rag.filter.assistant.recent",
      "trigger": {
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "rag.filter.assistant", "op": "active" },
          { "key": "context_usage_percent", "op": "gt", "value": 50 }
        ]
      },
      "state_enrichment": { "rag.limit": "5", "hint.brevity": "true" }
    },

    {
      "key": "chat.fallback",
      "trigger": {
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "rag.user_query", "op": "not_active" },
          { "source": "intent", "key": "rag.assistant_response", "op": "not_active" },
          { "key": "mode", "op": "eq", "value": "chat" }
        ]
      },
      "state_enrichment": { "procedure": "general_chat" }
    },

    {
      "key": "code.debug",
      "examples": [
        "debug kode ini", "perbaiki bug di fungsi",
        "kenapa error di baris ini", "tolong perbaiki kode saya"
      ],
      "threshold": 0.5,
      "parent": "code",
      "state_enrichment": { "procedure": "debug_protocol" }
    },
    {
      "key": "context_pressure",
      "trigger": {
        "conditions": [ { "key": "context_usage_percent", "op": "gt", "value": 80 } ]
      },
      "state_enrichment": { "hint.brevity": "true", "hint.max_tokens": "64" }
    },
    {
      "key": "first_turn",
      "trigger": {
        "conditions": [ { "key": "turn_count", "op": "eq", "value": 0 } ]
      },
      "state_enrichment": { "hint.introduce_self": "true" }
    }
  ]
}
````

## File: examples/intents.v5.json
````json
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
      { "key": "action.greet", "role": "action", "examples": ["halo", "hello", "hi", "selamat pagi"] },
      { "key": "action.debug", "role": "action", "examples": ["debug", "fix this", "perbaiki", "tolong perbaiki"] },
      { "key": "domain.code",  "role": "domain", "examples": ["kode bug error main.cpp", "compile error", "bug di fungsi"] },
      {
        "key": "domain.rag",
        "role": "domain",
        "examples": ["apa yang saya katakan", "tampilkan pesan saya", "apa jawaban kamu", "show my notes"],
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
        "key": "rag.filter.assistant",
        "match": "all",
        "conditions": [
          { "source": "intent", "key": "domain.rag", "op": "active" },
          { "source": "state",  "key": "cue.actor",  "op": "eq", "value": "assistant" }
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
      "rag.filter.assistant": { "rag.role_filter": "assistant" },
      "chat.fallback":   { "procedure": "general_chat" }
    }
  }
}
````

## File: include/intent-injector/embedding_adapter.hpp
````cpp
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::intent {

// Abstraksi embedding. Implementasi utama: RuntimeEmbeddingAdapter.
// Test bisa memakai mock tanpa model nyata.
class EmbeddingAdapter {
public:
    using Ptr = std::shared_ptr<EmbeddingAdapter>;
    virtual ~EmbeddingAdapter() = default;

    virtual bool initialize(const std::string& config_path) = 0;
    virtual bool ready() const = 0;
    virtual int  dimension() const = 0;

    // Fingerprint identitas embedding (model, dimensi, pooling, normalisasi).
    // Dipakai untuk validasi cache prototype.
    virtual std::string identity_fingerprint() const = 0;

    // Mengembalikan {} bila gagal.
    virtual std::vector<float> embed(const std::string& text) = 0;

    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) {
        std::vector<std::vector<float>> out;
        out.reserve(texts.size());
        for (const auto& t : texts) out.push_back(embed(t));
        return out;
    }
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/instruction_injector.hpp
````cpp
#pragma once
#include "intent-injector/intent_types.hpp"
#include <functional>
#include <string>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// HELPER OPSIONAL (Q3=A) — TIDAK dipanggil oleh IntentRecognizer.
// Caller memutuskan sendiri kapan memakainya, memakai SystemState yang sama.
// =============================================================================

enum class InjectionPosition { Prefix, Suffix, Wrap, Replace, Custom };

struct InjectionConfig {
    bool              enabled = true;
    InjectionPosition position = InjectionPosition::Prefix;
    size_t            max_instruction_chars = 500;
    int               max_active_rules = 4;
    std::string       separator = "\n";
    std::string       custom_template;
    std::string       default_open_tag  = "[INSTRUKSI]";
    std::string       default_close_tag = "";
};

struct InjectionRule {
    std::string name;
    std::function<bool(const SystemState&)>        condition;
    std::function<std::string(const SystemState&)> instruction;
    int         priority = 0;
    std::string group     = "prefix";   // "prefix" | "suffix"
    std::string open_tag  = "";         // kosong → default_open_tag
    std::string close_tag = "";
};

struct InjectionResult {
    std::string              final_user_message;
    std::vector<std::string> applied_rules;
    std::string              prefix_block;
    std::string              suffix_block;
    size_t                   total_chars = 0;
    bool                     enabled = false;
};

class InstructionInjector {
public:
    InstructionInjector() = default;
    explicit InstructionInjector(InjectionConfig config);

    void set_config(const InjectionConfig& cfg) { config_ = cfg; }
    const InjectionConfig& config() const { return config_; }
    void set_enabled(bool v) { config_.enabled = v; }

    void register_rule(InjectionRule rule);
    void unregister_rule(const std::string& name);
    void clear_rules();
    size_t rule_count() const { return rules_.size(); }
    bool has_rule(const std::string& name) const;

    std::string     inject(const std::string& user_input, const SystemState& state) const;
    InjectionResult inject_detailed(const std::string& user_input, const SystemState& state) const;
    std::string     build_instructions(const SystemState& state) const;

private:
    InjectionConfig config_;
    std::vector<InjectionRule> rules_;

    void sort_rules();
    std::string wrap(const std::string& raw, const InjectionRule& rule) const;
    std::string apply_template(const std::string& prefix, const std::string& suffix,
                               const std::string& user_input) const;
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/intent_classifier.hpp
````cpp
#pragma once
#include "intent-injector/embedding_adapter.hpp"
#include "intent-injector/intent_definition.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// Klasifikasi teks: prototype embedding per intent + cosine similarity.
// Hanya menangani intent yang punya `examples` (text/hybrid).
class IntentClassifier {
public:
    struct ClassificationOutput {
        std::vector<IntentMatch> matches;
        std::unordered_map<std::string, std::vector<float>> per_clause_scores;
        std::unordered_map<std::string, std::vector<float>> per_clause_raw_scores;
        std::vector<std::vector<ClauseAttentionLink>>       clause_attentions;
    };

    IntentClassifier(EmbeddingAdapter::Ptr adapter,
                     std::shared_ptr<const IntentDefinitionSet> defs);

    // Embed semua examples → prototype (rata-rata, L2-normalized).
    bool build_prototypes(std::string* error_out = nullptr);

    // Top-K kandidat, sorted desc by score. {} bila adapter belum siap /
    // embedding gagal / tidak ada prototype.
    std::vector<IntentMatch> classify(const std::string& text, int top_k) const;
    ClassificationOutput     classify_clauses(const std::vector<ClauseInfo>& clauses, int top_k) const;

    bool   has_prototypes() const { return !prototypes_.empty(); }
    size_t prototype_count() const { return prototypes_.size(); }

    // Persistensi binary dengan validasi fingerprint identitas embedding.
    bool save_prototypes(const std::string& path) const;
    bool load_prototypes(const std::string& path);

    const IntentDefinitionSet& definitions() const { return *defs_; }

private:
    EmbeddingAdapter::Ptr adapter_;
    std::shared_ptr<const IntentDefinitionSet> defs_;
    std::unordered_map<std::string, std::vector<float>> prototypes_;
    std::unordered_map<std::string, std::vector<float>> centered_prototypes_;
    std::unordered_map<std::string, std::vector<float>> negative_prototypes_;
    std::vector<float> center_vector_;

    static float cosine(const std::vector<float>& a, const std::vector<float>& b);
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/intent_definition.hpp
````cpp
#pragma once
#include "intent-injector/intent_types.hpp"
#include "intent-injector/text_preprocessor.hpp"
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// TRIGGER — kondisi state ATAU aktivasi intent lain (filter bertahap)
// =============================================================================
enum class ConditionSource { State, Intent };

enum class StateOp {
    Exists, NotExists, Eq, Ne, Gt, Ge, Lt, Le, Contains,
    Active, NotActive   // khusus source = Intent
};

struct TriggerCondition {
    std::string     key;                 // state key ATAU intent key
    StateOp         op = StateOp::Eq;
    std::string     value;               // hanya untuk op state
    ConditionSource source = ConditionSource::State;
    float           min_score = 0.0f;    // hanya untuk op Active
};

// Kompatibilitas dengan kode/tests lama
using StateCondition = TriggerCondition;

struct StateTrigger {
    std::vector<TriggerCondition> conditions;
    bool match_any = false;   // false = ALL, true = ANY
    bool empty() const { return conditions.empty(); }
};

// Status aktivasi intent yang sudah dievaluasi (untuk kondisi source=intent)
struct IntentActivation {
    bool  accepted = false;
    float score    = 0.0f;
};
using ActivationMap = std::unordered_map<std::string, IntentActivation>;

bool evaluate_condition(const TriggerCondition& c, const SystemState& s, const ActivationMap& act);
bool evaluate_trigger(const StateTrigger& t, const SystemState& s, const ActivationMap& act);

// Overload lama: state-only (intent dianggap tidak aktif)
bool evaluate_condition(const TriggerCondition& c, const SystemState& s);
bool evaluate_trigger(const StateTrigger& t, const SystemState& s);

// =============================================================================
// MODULATOR — saling menguatkan (+) & melemahkan (-) antar intent / state
// =============================================================================
enum class ModulatorSource { Intent, State };

struct IntentModulator {
    ModulatorSource source           = ModulatorSource::Intent;
    std::string     key;
    StateOp         state_op         = StateOp::Eq;
    std::string     state_value;
    float           min_score        = 0.0f;
    bool            require_accepted = false;
    float           delta            = 0.0f;
    float           weight           = 0.0f;
    bool            same_clause      = false;
};

struct CalibrationConfig {
    bool                     centering = false;
    std::vector<std::string> background_examples;
};

struct ClauseAttentionConfig {
    bool  enabled           = false;
    float temperature       = 0.25f;
    float self_weight       = 0.75f;
    float min_similarity    = 0.25f;
    bool  inherit_cues      = true;
    float min_cue_attention = 0.40f;
};

// =============================================================================
// INTENT DEFINITION
// =============================================================================
struct IntentDefinition {
    std::string              key;
    std::string              role = "domain";
    std::vector<std::string> examples;
    std::vector<std::string> negative_examples;
    float                    threshold = 0.6f;
    std::string              parent;
    std::map<std::string, std::string> metadata;
    std::map<std::string, std::string> state_enrichment;
    StateTrigger             trigger;
    std::vector<IntentModulator> modulators;
    int                      stage = 0;   // dihitung loader dari graf dependensi

    bool has_text()    const { return !examples.empty(); }
    bool has_trigger() const { return !trigger.empty(); }
};

struct IntentDefinitionSet {
    float default_threshold = 0.6f;
    int   default_top_k     = 3;
    int   modulation_passes = 1;
    bool  emit_diagnostics  = true;
    PreprocessingConfig   preprocessing;
    CalibrationConfig     calibration;
    ClauseAttentionConfig clause_attention;
    std::vector<IntentDefinition> intents;

    // Urutan evaluasi topologis (dependensi lebih dulu), deterministik.
    std::vector<size_t> evaluation_order;

    const IntentDefinition* find(const std::string& key) const;
};

// Loader JSON v2/v3 — melempar std::runtime_error bila tidak valid,
// termasuk referensi intent tak dikenal dan dependensi siklik.
IntentDefinitionSet parse_definitions(const std::string& json_text);
IntentDefinitionSet load_definitions_from_json(const std::string& path);

} // namespace simulacrum::intent
````

## File: include/intent-injector/intent_recognizer.hpp
````cpp
#pragma once
#include "intent-injector/intent_classifier.hpp"
#include "intent-injector/state_enricher.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>

namespace simulacrum::intent {

// =============================================================================
// FACADE UTAMA — sensor & decision-support, BUKAN actuator.
//
// process(IntentQuery) → IntentResult:
//   - matches        : kandidat teks/hybrid top-K
//   - state_matches  : trigger state yang fires
//   - state          : base_state yang sudah di-enrich
//
// Caller (Application / LAM Core) yang memutuskan tindakan: inject instruksi,
// pilih prosedur C-PROC, filter RAG, ubah sampling, logging, dll.
//
// Adapter boleh nullptr → hanya state-only intents yang aktif.
// =============================================================================
class IntentRecognizer {
public:
    IntentRecognizer(EmbeddingAdapter::Ptr adapter,
                     std::shared_ptr<const IntentDefinitionSet> defs);

    // Lifecycle prototype
    bool build_prototypes(std::string* error_out = nullptr);
    bool save_prototypes(const std::string& path) const;
    bool load_prototypes(const std::string& path);

    // API utama
    IntentResult process(const IntentQuery& query);

    // Konfigurasi
    void set_enabled(bool v) { enabled_.store(v, std::memory_order_release); }
    bool enabled() const     { return enabled_.load(std::memory_order_acquire); }
    void set_top_k(int k)    { top_k_.store(k, std::memory_order_release); }

    // Akses komponen (untuk custom enricher, diagnostik, dll)
    IntentClassifier& classifier() { return *classifier_; }
    StateEnricher&    enricher()   { return *enricher_; }

    IntentResult last_result() const;

private:
    EmbeddingAdapter::Ptr adapter_;
    std::shared_ptr<const IntentDefinitionSet> defs_;
    std::shared_ptr<IntentClassifier> classifier_;
    std::shared_ptr<StateEnricher>    enricher_;
    std::atomic<int>  top_k_{3};
    std::atomic<bool> enabled_{true};
    mutable std::mutex last_mutex_;
    IntentResult last_;
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/intent_types.hpp
````cpp
#pragma once
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// SYSTEM STATE — key-value generik dengan akses typed
// =============================================================================
struct SystemState {
    std::unordered_map<std::string, std::string> data;

    void set(const std::string& k, const char* v)        { data[k] = v ? v : ""; }
    void set(const std::string& k, const std::string& v) { data[k] = v; }
    void set(const std::string& k, int v)                { data[k] = std::to_string(v); }
    void set(const std::string& k, float v) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(9) << v;
        data[k] = oss.str();
    }
    void set(const std::string& k, double v) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(17) << v;
        data[k] = oss.str();
    }
    void set(const std::string& k, bool v)               { data[k] = v ? "true" : "false"; }

    std::string get_string(const std::string& k, const std::string& def = "") const {
        auto it = data.find(k);
        return it != data.end() ? it->second : def;
    }
    int get_int(const std::string& k, int def = 0) const {
        auto it = data.find(k);
        if (it == data.end()) return def;
        try { return std::stoi(it->second); } catch (...) { return def; }
    }
    float get_float(const std::string& k, float def = 0.0f) const {
        auto it = data.find(k);
        if (it == data.end()) return def;
        std::istringstream iss(it->second);
        iss.imbue(std::locale::classic());
        float v = def;
        char extra = '\0';
        if (!(iss >> v) || (iss >> extra) || !std::isfinite(v)) return def;
        return v;
    }
    bool get_bool(const std::string& k, bool def = false) const {
        auto it = data.find(k);
        if (it == data.end()) return def;
        return it->second == "true" || it->second == "1";
    }
    bool has(const std::string& k) const { return data.find(k) != data.end(); }
};

// =============================================================================
// INPUT — semua field opsional
// =============================================================================
struct IntentQuery {
    std::string text;    // opsional
    SystemState state;   // opsional
    int top_k = 0;       // 0 = pakai default recognizer

    bool has_text()  const { return !text.empty(); }
    bool has_state() const { return !state.data.empty(); }
};

// =============================================================================
// OUTPUT — klasifikasi murni, tanpa injection
// =============================================================================
enum class IntentSource { Text, State, Hybrid };

inline const char* intent_source_name(IntentSource s) {
    switch (s) {
        case IntentSource::Text:   return "text";
        case IntentSource::State:  return "state";
        case IntentSource::Hybrid: return "hybrid";
    }
    return "unknown";
}

struct ClauseInfo {
    size_t      index = 0;
    std::string raw_text;
    std::string clean_text;
    bool        is_full_text = false;
    bool        is_question  = false;
    std::map<std::string, std::string> extracted_cues;
};

struct ClauseAttentionLink {
    size_t source_clause = 0; // indeks pada IntentResult::clauses
    float  similarity    = 0.0f;
    float  weight        = 0.0f;
};

struct ScoreAdjustment {
    std::string source_key;
    std::string source_type; // "intent" | "state"
    float       delta = 0.0f;
};

struct IntentMatch {
    std::string  key;
    float        raw_score      = 0.0f; // cosine mentah sebelum kalibrasi & modulasi
    float        base_score     = 0.0f; // skor setelah kalibrasi (sebelum modulasi)
    float        score          = 0.0f; // skor final (setelah modulasi)
    float        threshold      = 0.0f;
    bool         accepted       = false;
    IntentSource source         = IntentSource::Text;
    std::string  role           = "domain";
    int          matched_clause = -1;
    std::map<std::string, std::string> metadata;
    std::vector<ScoreAdjustment>       adjustments;
    int          stage     = 0;   // BARU: kedalaman tahap (0 = tanpa dependensi intent)
};

struct ClauseIntentResult {
    size_t      clause_index = 0; // indeks pada IntentResult::clauses
    size_t      order        = 0; // urutan sekuensial (0, 1, 2, ...)
    std::string raw_text;
    std::string clean_text;
    bool        is_question  = false;

    std::map<std::string, std::string> cues;
    std::vector<ClauseAttentionLink>   attentions;

    std::vector<IntentMatch> matches;
    std::vector<IntentMatch> state_matches;

    std::string primary_intent;
    float       confidence = 0.0f;
    SystemState state;
};
enum class IntentStatus { Success, Disabled, NotReady, EmbeddingFailed, Error };

inline const char* intent_status_name(IntentStatus s) {
    switch (s) {
        case IntentStatus::Success:         return "success";
        case IntentStatus::Disabled:        return "disabled";
        case IntentStatus::NotReady:        return "not_ready";
        case IntentStatus::EmbeddingFailed: return "embedding_failed";
        case IntentStatus::Error:           return "error";
    }
    return "unknown";
}

struct IntentResult {
    IntentStatus status = IntentStatus::Success;
    std::string  error_message;

    std::vector<IntentMatch>        matches;        // top-K teks/hybrid (agregasi global)
    std::vector<IntentMatch>        state_matches;  // trigger fires global, stage terdalam dulu
    std::vector<ClauseInfo>         clauses;        // hasil pemecahan tahap 1 (SPOK/klausa)
    std::vector<ClauseIntentResult> clause_results; // hasil intent berurutan per klausa/pertanyaan

    std::string primary_intent;
    float       confidence = 0.0f;

    SystemState state;
    double      elapsed_ms = 0.0;
    bool        enabled    = true;
    std::string mode;
    int         max_stage  = 0;   // BARU: stage terdalam di antara yang accepted

    bool ok() const { return status == IntentStatus::Success; }
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/runtime_embedding_adapter.hpp
````cpp
#pragma once
#include "intent-injector/embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"
#include "runtime-engine/embedding_identity.hpp"

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace simulacrum::intent {

// Adapter ke runtime-engine. MEMINJAM Runtime (non-owning) — aplikasi yang
// memiliki instance Runtime dan bertanggung jawab atas lifecycle-nya.
//
// Thread-safety: initialize() dilindungi mutex; setelah ready(), embed()
// aman dipanggil concurrent (Runtime mengantre secara internal).
class RuntimeEmbeddingAdapter : public EmbeddingAdapter {
public:
    explicit RuntimeEmbeddingAdapter(engine::Runtime& runtime);

    bool initialize(const std::string& embedding_config_path) override;
    bool ready() const override;
    int  dimension() const override;
    std::string identity_fingerprint() const override;

    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;

private:
    engine::Runtime*          runtime_;
    std::string               config_path_;
    engine::EmbeddingIdentity identity_;
    std::atomic<bool>         ready_{false};
    std::mutex                init_mutex_;
    mutable std::shared_mutex rw_mutex_;
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/state_enricher.hpp
````cpp
#pragma once
#include "intent-injector/intent_definition.hpp"
#include "intent-injector/intent_types.hpp"
#include <functional>
#include <memory>

namespace simulacrum::intent {

// Q1=C: default enricher internal + callback custom (berjalan SETELAH default).
//
// Aturan prioritas default:
//   1. Nilai yang sudah ada di base_state TIDAK di-overwrite.
//   2. Match ber-skor lebih tinggi menang atas match ber-skor lebih rendah.
//
// Placeholder pada template state_enrichment:
//   {key}        → key intent
//   {score}      → skor (3 desimal)
//   {state.NAMA} → nilai dari base_state (kosong bila tidak ada)
class StateEnricher {
public:
    using EnrichFn = std::function<void(const std::vector<IntentMatch>& accepted,
                                        const SystemState& base,
                                        SystemState& out)>;

    explicit StateEnricher(std::shared_ptr<const IntentDefinitionSet> defs);

    void set_default_enabled(bool v) { default_enabled_ = v; }
    void set_enricher(EnrichFn fn)   { custom_ = std::move(fn); }

    SystemState enrich(const std::vector<IntentMatch>& accepted,
                       const SystemState& base) const;

private:
    std::shared_ptr<const IntentDefinitionSet> defs_;
    bool     default_enabled_ = true;
    EnrichFn custom_;

    static std::string expand(const std::string& tpl,
                              const IntentMatch& m,
                              const SystemState& base);
};

} // namespace simulacrum::intent
````

## File: include/intent-injector/text_preprocessor.hpp
````cpp
#pragma once
#include "intent-injector/intent_types.hpp"
#include <cstddef>
#include <string>
#include <vector>

namespace simulacrum::intent {

struct ClauseSplitConfig {
    bool                     enabled           = false;
    std::vector<std::string> delimiters        = {";", ".", "?", "!", "\n", ","};
    std::vector<std::string> connectors;
    size_t                   min_clause_chars  = 2;
    size_t                   max_clauses       = 6;
    bool                     include_full_text = true;
};

struct MultiQuestionConfig {
    bool                     enabled = false;
    std::vector<std::string> question_markers;
    std::vector<std::string> split_conjunctions;
    std::vector<std::string> strip_leading_conjunctions;
    bool                     evaluate_per_unit = true;
};

struct CueRule {
    std::string              key;
    std::string              value;
    std::vector<std::string> patterns;
    bool                     strip_from_clause = false;
};

struct PreprocessingConfig {
    ClauseSplitConfig    clause_split;
    MultiQuestionConfig  multi_question;
    std::vector<CueRule> cues;
};

// Pre-filter Tahap 1 untuk bahasa berspasi: memecah kalimat majemuk menjadi
// klausa-klausa serta mengekstrak & opsional membersihkan cue (actor/time/style).
class TextPreprocessor {
public:
    explicit TextPreprocessor(const PreprocessingConfig& cfg);
    std::vector<ClauseInfo> process(const std::string& text) const;

private:
    PreprocessingConfig cfg_;
};

} // namespace simulacrum::intent
````

## File: src/instruction_injector.cpp
````cpp
#include "intent-injector/instruction_injector.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

namespace simulacrum::intent {

InstructionInjector::InstructionInjector(InjectionConfig config)
    : config_(std::move(config)) {}

void InstructionInjector::register_rule(InjectionRule rule) {
    if (rule.name.empty() || !rule.condition || !rule.instruction) return;
    auto it = std::find_if(rules_.begin(), rules_.end(),
                           [&](const InjectionRule& r) { return r.name == rule.name; });
    if (it != rules_.end()) *it = std::move(rule);
    else rules_.push_back(std::move(rule));
    sort_rules();
}

void InstructionInjector::unregister_rule(const std::string& name) {
    rules_.erase(std::remove_if(rules_.begin(), rules_.end(),
                                [&](const InjectionRule& r) { return r.name == name; }),
                 rules_.end());
}

void InstructionInjector::clear_rules() { rules_.clear(); }

bool InstructionInjector::has_rule(const std::string& name) const {
    return std::any_of(rules_.begin(), rules_.end(),
                       [&](const InjectionRule& r) { return r.name == name; });
}

std::string InstructionInjector::inject(const std::string& user_input,
                                        const SystemState& state) const {
    return inject_detailed(user_input, state).final_user_message;
}

InjectionResult InstructionInjector::inject_detailed(const std::string& user_input,
                                                     const SystemState& state) const {
    InjectionResult res;
    res.enabled = config_.enabled;
    res.final_user_message = user_input;
    if (!config_.enabled || rules_.empty()) return res;

    std::ostringstream po, so;
    size_t pt = 0, st = 0;
    int applied = 0;

    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (!rule.condition(state)) continue;

        std::string wrapped = wrap(rule.instruction(state), rule);
        const size_t sep_len = (rule.group == "suffix")
            ? (st > 0 ? config_.separator.size() : 0)
            : (pt > 0 ? config_.separator.size() : 0);
        if (pt + st + sep_len + wrapped.size() > config_.max_instruction_chars) break;

        if (rule.group == "suffix") {
            if (st > 0) so << config_.separator;
            so << wrapped;
            st += sep_len + wrapped.size();
        } else {
            if (pt > 0) po << config_.separator;
            po << wrapped;
            pt += sep_len + wrapped.size();
        }
        res.applied_rules.push_back(rule.name);
        ++applied;
    }

    res.prefix_block = po.str();
    res.suffix_block = so.str();
    res.total_chars  = res.prefix_block.size() + res.suffix_block.size();
    res.final_user_message = apply_template(res.prefix_block, res.suffix_block, user_input);
    return res;
}

std::string InstructionInjector::build_instructions(const SystemState& state) const {
    if (!config_.enabled) return "";
    std::ostringstream oss;
    size_t total = 0;
    int applied = 0;
    for (const auto& rule : rules_) {
        if (applied >= config_.max_active_rules) break;
        if (!rule.condition(state)) continue;
        std::string wrapped = wrap(rule.instruction(state), rule);
        const size_t sep_len = applied > 0 ? config_.separator.size() : 0;
        if (total + sep_len + wrapped.size() > config_.max_instruction_chars) break;
        if (applied > 0) oss << config_.separator;
        oss << wrapped;
        total += sep_len + wrapped.size();
        ++applied;
    }
    return oss.str();
}

void InstructionInjector::sort_rules() {
    std::sort(rules_.begin(), rules_.end(),
              [](const InjectionRule& a, const InjectionRule& b) {
                  return a.priority > b.priority;
              });
}

std::string InstructionInjector::wrap(const std::string& raw, const InjectionRule& rule) const {
    const std::string& open  = rule.open_tag.empty()  ? config_.default_open_tag  : rule.open_tag;
    const std::string& close = rule.close_tag.empty() ? config_.default_close_tag : rule.close_tag;
    std::ostringstream oss;
    if (!open.empty()) oss << open << " ";
    oss << raw;
    if (!close.empty()) oss << " " << close;
    return oss.str();
}

std::string InstructionInjector::apply_template(const std::string& prefix,
                                                const std::string& suffix,
                                                const std::string& user_input) const {
    switch (config_.position) {
        case InjectionPosition::Prefix:
            if (prefix.empty()) return user_input;
            return prefix + config_.separator + config_.separator + user_input;
        case InjectionPosition::Suffix:
            if (suffix.empty()) return user_input;
            return user_input + config_.separator + config_.separator + suffix;
        case InjectionPosition::Wrap: {
            std::string r = user_input;
            if (!prefix.empty()) r = prefix + config_.separator + config_.separator + r;
            if (!suffix.empty()) r = r + config_.separator + config_.separator + suffix;
            return r;
        }
        case InjectionPosition::Replace: {
            std::string c;
            if (!prefix.empty()) c += prefix;
            if (!suffix.empty()) {
                if (!c.empty()) c += config_.separator;
                c += suffix;
            }
            return c.empty() ? user_input : c;
        }
        case InjectionPosition::Custom: {
            const std::string& tpl = config_.custom_template;
            std::string out;
            out.reserve(tpl.size() + prefix.size() + suffix.size() + user_input.size());
            size_t i = 0;
            while (i < tpl.size()) {
                if (tpl[i] == '{') {
                    if (tpl.compare(i, 21, "{instructions_prefix}") == 0) {
                        out += prefix;
                        i += 21;
                        continue;
                    }
                    if (tpl.compare(i, 21, "{instructions_suffix}") == 0) {
                        out += suffix;
                        i += 21;
                        continue;
                    }
                    if (tpl.compare(i, 12, "{user_input}") == 0) {
                        out += user_input;
                        i += 12;
                        continue;
                    }
                }
                out.push_back(tpl[i]);
                ++i;
            }
            return out;
        }
    }
    return user_input;
}

} // namespace simulacrum::intent
````

## File: src/intent_classifier.cpp
````cpp
#include "intent-injector/intent_classifier.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

namespace {
constexpr uint32_t kProtoMagic   = 0x534D4950u; // "SMIP"
constexpr uint32_t kProtoVersion = 4;
constexpr uint32_t kMaxIntents   = 100000;
constexpr uint32_t kMaxKeyLen    = 4096;
constexpr uint32_t kMaxDim       = 65536;

void write_u32(std::ostream& o, uint32_t v) {
    o.write(reinterpret_cast<const char*>(&v), sizeof(v));
}
bool read_u32(std::istream& i, uint32_t& v) {
    i.read(reinterpret_cast<char*>(&v), sizeof(v));
    return static_cast<bool>(i);
}
void write_str(std::ostream& o, const std::string& s) {
    write_u32(o, static_cast<uint32_t>(s.size()));
    o.write(s.data(), static_cast<std::streamsize>(s.size()));
}
bool read_str(std::istream& i, std::string& s, uint32_t max_len) {
    uint32_t len = 0;
    if (!read_u32(i, len) || len > max_len) return false;
    s.resize(len);
    if (len > 0) i.read(&s[0], len);
    return static_cast<bool>(i);
}

uint64_t definitions_fingerprint(const IntentDefinitionSet& defs) {
    uint64_t hash = 14695981039346656037ull;
    auto add_bytes = [&hash](const std::string& s) {
        for (unsigned char c : s) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0xffu;
        hash *= 1099511628211ull;
    };
    add_bytes(defs.calibration.centering ? "c1" : "c0");
    for (const auto& b : defs.calibration.background_examples) add_bytes(b);
    for (const auto& def : defs.intents) {
        if (!def.has_text()) continue;
        add_bytes(def.key);
        for (const auto& ex : def.examples) add_bytes(ex);
        add_bytes("--neg--");
        for (const auto& neg : def.negative_examples) add_bytes(neg);
    }
    return hash;
}

std::vector<float> average_and_normalize(const std::vector<std::vector<float>>& vecs) {
    std::vector<float> proto;
    size_t valid = 0;
    for (const auto& e : vecs) {
        if (e.empty()) continue;
        if (proto.empty()) proto.assign(e.size(), 0.0f);
        if (e.size() != proto.size()) continue;
        for (size_t i = 0; i < e.size(); ++i) proto[i] += e[i];
        ++valid;
    }
    if (valid == 0 || proto.empty()) return {};
    float norm = 0.0f;
    for (float& v : proto) { v /= static_cast<float>(valid); norm += v * v; }
    norm = std::sqrt(norm);
    if (norm <= 1e-10f) return {};
    for (float& v : proto) v /= norm;
    return proto;
}

std::vector<float> subtract_and_normalize(const std::vector<float>& v,
                                          const std::vector<float>& center) {
    if (center.empty() || v.size() != center.size()) return v;
    std::vector<float> out(v.size());
    float norm = 0.0f;
    for (size_t i = 0; i < v.size(); ++i) {
        out[i] = v[i] - center[i];
        norm += out[i] * out[i];
    }
    norm = std::sqrt(norm);
    if (norm <= 1e-6f) return v;
    for (float& x : out) x /= norm;
    return out;
}
} // namespace

IntentClassifier::IntentClassifier(EmbeddingAdapter::Ptr adapter,
                                   std::shared_ptr<const IntentDefinitionSet> defs)
    : adapter_(std::move(adapter)), defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
}

bool IntentClassifier::build_prototypes(std::string* error_out) {
    prototypes_.clear();
    centered_prototypes_.clear();
    negative_prototypes_.clear();
    center_vector_.clear();

    size_t text_intents = 0;
    for (const auto& def : defs_->intents)
        if (def.has_text()) ++text_intents;
    if (text_intents == 0) return true; // state-only: tidak butuh adapter

    if (!adapter_ || !adapter_->ready()) {
        if (error_out) *error_out = "embedding adapter belum siap";
        return false;
    }

    std::vector<std::vector<float>> raw_neg_pool;
    size_t built = 0;
    for (const auto& def : defs_->intents) {
        if (!def.has_text()) continue;
        auto embeddings = adapter_->embed_batch(def.examples);
        auto proto = average_and_normalize(embeddings);
        if (proto.empty()) continue;
        prototypes_[def.key] = std::move(proto);
        ++built;

        if (!def.negative_examples.empty()) {
            auto neg_embs = adapter_->embed_batch(def.negative_examples);
            auto neg_proto = average_and_normalize(neg_embs);
            if (!neg_proto.empty()) negative_prototypes_[def.key] = std::move(neg_proto);
        }
    }

    if (built == 0) {
        if (error_out) *error_out = "semua prototype gagal dibangun (embedding gagal?)";
        return false;
    }
    if (built < text_intents && error_out) {
        *error_out = "sebagian prototype gagal: " + std::to_string(built) + "/" +
                     std::to_string(text_intents);
    }

    if (defs_->calibration.centering) {
        std::vector<std::vector<float>> mu_pool;
        for (const auto& [k, p] : prototypes_) { (void)k; mu_pool.push_back(p); }
        if (!defs_->calibration.background_examples.empty()) {
            auto bg_embs = adapter_->embed_batch(defs_->calibration.background_examples);
            for (const auto& b : bg_embs) {
                if (!b.empty()) mu_pool.push_back(b);
            }
        }
        if (mu_pool.size() >= 2 && !mu_pool[0].empty()) {
            const size_t dim = mu_pool[0].size();
            std::vector<float> mu(dim, 0.0f);
            size_t cnt = 0;
            for (const auto& v : mu_pool) {
                if (v.size() != dim) continue;
                for (size_t i = 0; i < dim; ++i) mu[i] += v[i];
                ++cnt;
            }
            if (cnt >= 2) {
                for (float& x : mu) x /= static_cast<float>(cnt);
                center_vector_ = std::move(mu);
            }
        }
        for (const auto& [k, p] : prototypes_) {
            centered_prototypes_[k] = subtract_and_normalize(p, center_vector_);
        }
        for (auto& [k, np] : negative_prototypes_) {
            np = subtract_and_normalize(np, center_vector_);
        }
    }

    return true;
}

std::vector<IntentMatch> IntentClassifier::classify(const std::string& text, int top_k) const {
    if (text.empty()) return {};
    ClauseInfo c;
    c.index = 0;
    c.raw_text = text;
    c.clean_text = text;
    c.is_full_text = true;
    return classify_clauses({c}, top_k).matches;
}

IntentClassifier::ClassificationOutput IntentClassifier::classify_clauses(
        const std::vector<ClauseInfo>& clauses, int top_k) const {
    ClassificationOutput out;
    if (clauses.empty() || prototypes_.empty() || !adapter_ || !adapter_->ready()) return out;

    std::vector<std::string> texts;
    texts.reserve(clauses.size());
    for (const auto& c : clauses) {
        texts.push_back(c.clean_text.empty() ? c.raw_text : c.clean_text);
    }
    auto embeddings = adapter_->embed_batch(texts);
    if (embeddings.size() != texts.size()) return out;

    bool any_valid = false;
    std::vector<std::vector<float>> centered_queries(embeddings.size());
    for (size_t i = 0; i < embeddings.size(); ++i) {
        if (!embeddings[i].empty()) {
            any_valid = true;
            centered_queries[i] = subtract_and_normalize(embeddings[i], center_vector_);
        }
    }
    if (!any_valid) return out;

    const bool use_center = !center_vector_.empty();

    // [Attention Antar-Klausa] Hanya antar-unit klausa (bukan full_text gabungan)
    out.clause_attentions.resize(clauses.size());
    std::vector<std::vector<float>> attended_queries(embeddings.size());
    for (size_t i = 0; i < embeddings.size(); ++i) {
        attended_queries[i] = use_center ? centered_queries[i] : embeddings[i];
    }

    if (defs_->clause_attention.enabled) {
        std::vector<size_t> unit_indices;
        unit_indices.reserve(clauses.size());
        const bool skip_full = (clauses.size() > 1 && clauses[0].is_full_text);
        for (size_t i = 0; i < clauses.size(); ++i) {
            if (skip_full && i == 0) continue;
            if (!attended_queries[i].empty()) unit_indices.push_back(i);
        }
        if (unit_indices.size() >= 2) {
            const auto& acfg = defs_->clause_attention;
            std::vector<std::vector<float>> next_queries = attended_queries;
            for (size_t a : unit_indices) {
                struct Cand { size_t b; float sim; float exp_w; };
                std::vector<Cand> cands;
                float max_sim = -2.0f;
                for (size_t b : unit_indices) {
                    if (a == b) continue;
                    const float sim = cosine(attended_queries[a], attended_queries[b]);
                    if (sim >= acfg.min_similarity) {
                        cands.push_back({b, sim, 0.0f});
                        if (sim > max_sim) max_sim = sim;
                    }
                }
                if (cands.empty()) continue;
                float sum_exp = 0.0f;
                for (auto& c : cands) {
                    c.exp_w = std::exp((c.sim - max_sim) / acfg.temperature);
                    sum_exp += c.exp_w;
                }
                if (sum_exp <= 1e-12f) continue;
                const size_t dim = attended_queries[a].size();
                std::vector<float> mixed(dim, 0.0f);
                const float w_self  = acfg.self_weight;
                const float w_other = 1.0f - w_self;
                for (size_t d = 0; d < dim; ++d) mixed[d] = w_self * attended_queries[a][d];
                for (const auto& c : cands) {
                    const float w = c.exp_w / sum_exp;
                    out.clause_attentions[a].push_back({clauses[c.b].index, c.sim, w});
                    for (size_t d = 0; d < dim; ++d) {
                        mixed[d] += (w_other * w) * attended_queries[c.b][d];
                    }
                }
                float norm = 0.0f;
                for (float x : mixed) norm += x * x;
                norm = std::sqrt(norm);
                if (norm > 1e-10f) {
                    for (float& x : mixed) x /= norm;
                    next_queries[a] = std::move(mixed);
                }
            }
            attended_queries = std::move(next_queries);
        }
    }

    for (const auto& def : defs_->intents) {
        if (!def.has_text()) continue;
        auto it = prototypes_.find(def.key);
        if (it == prototypes_.end()) continue;
        auto cit = use_center ? centered_prototypes_.find(def.key) : prototypes_.end();
        const auto& pos_vec = (use_center && cit != centered_prototypes_.end())
                                  ? cit->second
                                  : it->second;
        auto nit = negative_prototypes_.find(def.key);

        std::vector<float> cscores(clauses.size(), 0.0f);
        std::vector<float> rscores(clauses.size(), 0.0f);
        float best_cal = -2.0f;
        float best_raw = 0.0f;
        int   best_idx = -1;

        for (size_t c = 0; c < clauses.size(); ++c) {
            if (embeddings[c].empty()) continue;
            const float raw_s = cosine(embeddings[c], it->second);
            const float pos_s = (use_center || defs_->clause_attention.enabled)
                                    ? cosine(attended_queries[c], pos_vec)
                                    : raw_s;
            const float neg_s = (nit != negative_prototypes_.end())
                                    ? std::max(0.0f, cosine(attended_queries[c], nit->second))
                                    : 0.0f;
            const float cal_s = pos_s - neg_s;
            cscores[c] = cal_s;
            rscores[c] = raw_s;
            if (best_idx < 0 || cal_s > best_cal + 1e-5f ||
                (std::abs(cal_s - best_cal) <= 1e-5f && !clauses[c].is_full_text && clauses[best_idx].is_full_text)) {
                best_cal = cal_s;
                best_raw = raw_s;
                best_idx = static_cast<int>(c);
            }
        }
        if (best_idx < 0) continue;

        IntentMatch m;
        m.key            = def.key;
        m.raw_score      = best_raw;
        m.base_score     = best_cal;
        m.score          = best_cal;
        m.threshold      = def.threshold;
        m.accepted       = m.score >= def.threshold;
        m.source         = IntentSource::Text;
        m.role           = def.role;
        m.matched_clause = static_cast<int>(clauses[best_idx].index);
        m.metadata       = def.metadata;
        out.per_clause_scores[def.key]     = std::move(cscores);
        out.per_clause_raw_scores[def.key] = std::move(rscores);
        out.matches.push_back(std::move(m));
    }

    std::sort(out.matches.begin(), out.matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    if (top_k > 0 && static_cast<int>(out.matches.size()) > top_k) out.matches.resize(top_k);
    return out;
}

float IntentClassifier::cosine(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return 0.0f;
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    const float denom = std::sqrt(na) * std::sqrt(nb);
    return denom > 1e-12f ? dot / denom : 0.0f;
}

// =============================================================================
// PERSISTENSI — fingerprint identitas embedding wajib cocok
// =============================================================================
bool IntentClassifier::save_prototypes(const std::string& path) const {
    if (!adapter_ || !adapter_->ready()) return false;

    const auto suffix = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path target_path(path);
    const std::filesystem::path temp_path(path + ".tmp." + suffix);

    std::error_code ec;
    if (!target_path.parent_path().empty()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
        if (ec) return false;
    }

    std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    write_u32(out, kProtoMagic);
    write_u32(out, kProtoVersion);
    write_str(out, adapter_->identity_fingerprint());
    const uint64_t defs_hash = definitions_fingerprint(*defs_);
    out.write(reinterpret_cast<const char*>(&defs_hash), sizeof(defs_hash));

    auto write_vec_map = [&](const std::unordered_map<std::string, std::vector<float>>& mp) {
        write_u32(out, static_cast<uint32_t>(mp.size()));
        for (const auto& [key, proto] : mp) {
            write_str(out, key);
            write_u32(out, static_cast<uint32_t>(proto.size()));
            out.write(reinterpret_cast<const char*>(proto.data()),
                      static_cast<std::streamsize>(proto.size() * sizeof(float)));
        }
    };

    write_u32(out, static_cast<uint32_t>(center_vector_.size()));
    if (!center_vector_.empty()) {
        out.write(reinterpret_cast<const char*>(center_vector_.data()),
                  static_cast<std::streamsize>(center_vector_.size() * sizeof(float)));
    }
    write_vec_map(prototypes_);
    write_vec_map(centered_prototypes_);
    write_vec_map(negative_prototypes_);
    out.flush();
    const bool ok = static_cast<bool>(out);
    out.close();
    if (!ok) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }

    std::filesystem::rename(temp_path, target_path, ec);
    if (ec) {
        std::filesystem::remove(temp_path, ec);
        return false;
    }
    return true;
}

bool IntentClassifier::load_prototypes(const std::string& path) {
    if (!adapter_ || !adapter_->ready()) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    uint32_t magic = 0, version = 0, count = 0;
    std::string fingerprint;
    uint64_t defs_hash = 0;
    uint32_t center_dim = 0;
    if (!read_u32(in, magic) || magic != kProtoMagic ||
        !read_u32(in, version) || version != kProtoVersion ||
        !read_str(in, fingerprint, kMaxKeyLen) ||
        fingerprint != adapter_->identity_fingerprint() ||
        !in.read(reinterpret_cast<char*>(&defs_hash), sizeof(defs_hash)) ||
        defs_hash != definitions_fingerprint(*defs_) ||
        !read_u32(in, center_dim) || center_dim > kMaxDim) {
        return false;
    }

    const int expected_dim = adapter_->dimension();
    if (center_dim > 0 && expected_dim > 0 && center_dim != static_cast<uint32_t>(expected_dim)) {
        return false;
    }
    std::vector<float> loaded_center(center_dim);
    if (center_dim > 0) {
        in.read(reinterpret_cast<char*>(loaded_center.data()),
                static_cast<std::streamsize>(center_dim * sizeof(float)));
        if (!in) return false;
        for (float v : loaded_center) {
            if (!std::isfinite(v)) return false;
        }
    }

    auto read_vec_map = [&](std::unordered_map<std::string, std::vector<float>>& dest) -> bool {
        if (!read_u32(in, count) || count > kMaxIntents) return false;
        for (uint32_t i = 0; i < count; ++i) {
            std::string key;
            uint32_t dim = 0;
            if (!read_str(in, key, kMaxKeyLen) || key.empty() ||
                !read_u32(in, dim) || dim == 0 || dim > kMaxDim ||
                (expected_dim > 0 && dim != static_cast<uint32_t>(expected_dim)) ||
                !defs_->find(key)) {
                return false;
            }
            std::vector<float> proto(dim);
            in.read(reinterpret_cast<char*>(proto.data()),
                    static_cast<std::streamsize>(dim * sizeof(float)));
            if (!in) return false;
            for (float v : proto) {
                if (!std::isfinite(v)) return false;
            }
            dest.emplace(std::move(key), std::move(proto));
        }
        return true;
    };

    std::unordered_map<std::string, std::vector<float>> loaded_raw, loaded_cen, loaded_neg;
    if (!read_vec_map(loaded_raw) || !read_vec_map(loaded_cen) || !read_vec_map(loaded_neg)) {
        return false;
    }
    if (in.peek() != std::char_traits<char>::eof()) return false;

    center_vector_       = std::move(loaded_center);
    prototypes_          = std::move(loaded_raw);
    centered_prototypes_ = std::move(loaded_cen);
    negative_prototypes_ = std::move(loaded_neg);
    return true;
}

} // namespace simulacrum::intent
````

## File: src/intent_definition.cpp
````cpp
#include "intent-injector/intent_definition.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace simulacrum::intent {

using json = nlohmann::json;

namespace {

bool as_number(const std::string& s, double& out) {
    if (s.empty()) return false;
    std::istringstream iss(s);
    iss.imbue(std::locale::classic());
    double v = 0.0;
    if (!(iss >> std::noskipws >> v) || !iss.eof() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

StateOp parse_op(const std::string& s) {
    if (s == "exists")     return StateOp::Exists;
    if (s == "not_exists") return StateOp::NotExists;
    if (s == "eq")         return StateOp::Eq;
    if (s == "ne")         return StateOp::Ne;
    if (s == "gt")         return StateOp::Gt;
    if (s == "ge" || s == "gte") return StateOp::Ge;
    if (s == "lt")         return StateOp::Lt;
    if (s == "le" || s == "lte") return StateOp::Le;
    if (s == "contains")   return StateOp::Contains;
    if (s == "active")     return StateOp::Active;
    if (s == "not_active") return StateOp::NotActive;
    throw std::runtime_error("trigger op tidak dikenal: '" + s + "'");
}

std::string value_to_string(const json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number() || v.is_boolean()) return v.dump();
    throw std::runtime_error("nilai harus string, number, atau boolean");
}

std::map<std::string, std::string> parse_string_map(const json& obj, const std::string& ctx) {
    if (!obj.is_object()) throw std::runtime_error(ctx + " harus object");
    std::map<std::string, std::string> out;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        out[it.key()] = value_to_string(it.value());
    }
    return out;
}

TriggerCondition parse_condition(const json& jc, const std::string& intent_key) {
    TriggerCondition c;
    c.key = jc.value("key", "");
    if (c.key.empty()) throw std::runtime_error(intent_key + ": condition tanpa key");

    const std::string src = jc.value("source", "state");
    if (src == "state")       c.source = ConditionSource::State;
    else if (src == "intent") c.source = ConditionSource::Intent;
    else throw std::runtime_error(intent_key + ": source harus 'state' atau 'intent'");

    if (!jc.contains("op")) throw std::runtime_error(intent_key + ": condition tanpa op");
    c.op = parse_op(jc["op"].get<std::string>());

    if (c.source == ConditionSource::Intent) {
        if (c.op != StateOp::Active && c.op != StateOp::NotActive) {
            throw std::runtime_error(intent_key + ": op intent harus 'active' atau 'not_active'");
        }
        if (jc.contains("min_score")) {
            if (c.op != StateOp::Active) {
                throw std::runtime_error(intent_key + ": min_score hanya valid untuk op 'active'");
            }
            c.min_score = jc["min_score"].get<float>();
            if (!std::isfinite(c.min_score) || c.min_score < -1.0f || c.min_score > 1.0f) {
                throw std::runtime_error(intent_key + ": min_score harus di rentang [-1, 1]");
            }
        }
    } else {
        if (c.op == StateOp::Active || c.op == StateOp::NotActive) {
            throw std::runtime_error(intent_key + ": op active/not_active butuh source='intent'");
        }
        if (c.op != StateOp::Exists && c.op != StateOp::NotExists) {
            if (!jc.contains("value")) {
                throw std::runtime_error(intent_key + ": op '" +
                    jc["op"].get<std::string>() + "' butuh 'value'");
            }
            c.value = value_to_string(jc["value"]);
        }
    }
    return c;
}

PreprocessingConfig parse_preprocessing(const json& jp) {
    if (!jp.is_object()) throw std::runtime_error("preprocessing harus object");
    PreprocessingConfig cfg;
    if (jp.contains("clause_split")) {
        const auto& jc = jp["clause_split"];
        if (!jc.is_object()) throw std::runtime_error("preprocessing.clause_split harus object");
        cfg.clause_split.enabled           = jc.value("enabled", false);
        cfg.clause_split.min_clause_chars  = jc.value("min_clause_chars", size_t{2});
        cfg.clause_split.max_clauses       = jc.value("max_clauses", size_t{6});
        cfg.clause_split.include_full_text = jc.value("include_full_text", true);
        if (jc.contains("delimiters")) {
            cfg.clause_split.delimiters.clear();
            for (const auto& d : jc["delimiters"]) {
                if (!d.is_string() || d.get<std::string>().empty()) {
                    throw std::runtime_error("clause_split.delimiters harus array string non-empty");
                }
                cfg.clause_split.delimiters.push_back(d.get<std::string>());
            }
        }
        if (jc.contains("connectors")) {
            cfg.clause_split.connectors.clear();
            for (const auto& c : jc["connectors"]) {
                if (!c.is_string() || c.get<std::string>().empty()) {
                    throw std::runtime_error("clause_split.connectors harus array string non-empty");
                }
                cfg.clause_split.connectors.push_back(c.get<std::string>());
            }
        }
    }
    if (jp.contains("multi_question")) {
        const auto& jmq = jp["multi_question"];
        if (!jmq.is_object()) throw std::runtime_error("preprocessing.multi_question harus object");
        cfg.multi_question.enabled           = jmq.value("enabled", false);
        cfg.multi_question.evaluate_per_unit = jmq.value("evaluate_per_unit", true);
        auto read_str_list = [&](const char* field, std::vector<std::string>& target) {
            if (!jmq.contains(field)) return;
            if (!jmq[field].is_array()) {
                throw std::runtime_error(std::string("multi_question.") + field + " harus array");
            }
            target.clear();
            for (const auto& item : jmq[field]) {
                if (!item.is_string() || item.get<std::string>().empty()) {
                    throw std::runtime_error(std::string("multi_question.") + field + " harus string non-empty");
                }
                target.push_back(item.get<std::string>());
            }
        };
        read_str_list("question_markers", cfg.multi_question.question_markers);
        read_str_list("split_conjunctions", cfg.multi_question.split_conjunctions);
        read_str_list("strip_leading_conjunctions", cfg.multi_question.strip_leading_conjunctions);
    }
    if (jp.contains("cues")) {
        if (!jp["cues"].is_array()) throw std::runtime_error("preprocessing.cues harus array");
        for (const auto& jq : jp["cues"]) {
            CueRule r;
            r.key = jq.value("key", "");
            if (r.key.empty()) throw std::runtime_error("cue tanpa 'key'");
            if (!jq.contains("value")) throw std::runtime_error("cue '" + r.key + "' tanpa 'value'");
            r.value = value_to_string(jq["value"]);
            r.strip_from_clause = jq.value("strip_from_clause", false);
            if (!jq.contains("patterns") || !jq["patterns"].is_array() || jq["patterns"].empty()) {
                throw std::runtime_error("cue '" + r.key + "' wajib punya 'patterns' non-empty");
            }
            for (const auto& p : jq["patterns"]) {
                if (!p.is_string() || p.get<std::string>().empty()) {
                    throw std::runtime_error("cue '" + r.key + "': pattern harus string non-empty");
                }
                r.patterns.push_back(p.get<std::string>());
            }
            cfg.cues.push_back(std::move(r));
        }
    }
    return cfg;
}

ClauseAttentionConfig parse_clause_attention(const json& ja) {
    if (!ja.is_object()) throw std::runtime_error("clause_attention harus object");
    ClauseAttentionConfig cfg;
    cfg.enabled           = ja.value("enabled", false);
    cfg.temperature       = ja.value("temperature", 0.25f);
    cfg.self_weight       = ja.value("self_weight", 0.75f);
    cfg.min_similarity    = ja.value("min_similarity", 0.25f);
    cfg.inherit_cues      = ja.value("inherit_cues", true);
    cfg.min_cue_attention = ja.value("min_cue_attention", 0.40f);
    if (!std::isfinite(cfg.temperature) || cfg.temperature <= 0.0f ||
        !std::isfinite(cfg.self_weight) || cfg.self_weight < 0.0f || cfg.self_weight > 1.0f ||
        !std::isfinite(cfg.min_similarity) || cfg.min_similarity < -1.0f || cfg.min_similarity > 1.0f ||
        !std::isfinite(cfg.min_cue_attention) || cfg.min_cue_attention < 0.0f || cfg.min_cue_attention > 1.0f) {
        throw std::runtime_error("parameter clause_attention di luar rentang valid");
    }
    return cfg;
}

IntentModulator parse_modulator(const json& jm, const std::string& intent_key) {
    if (!jm.is_object()) throw std::runtime_error(intent_key + ": modulator harus object");
    IntentModulator m;
    m.key = jm.value("key", "");
    if (m.key.empty()) throw std::runtime_error(intent_key + ": modulator tanpa 'key'");

    const std::string src = jm.value("source", "intent");
    if (src == "intent")      m.source = ModulatorSource::Intent;
    else if (src == "state")  m.source = ModulatorSource::State;
    else throw std::runtime_error(intent_key + ": modulator source harus 'intent' atau 'state'");

    m.min_score        = jm.value("min_score", 0.0f);
    m.require_accepted = jm.value("require_accepted", false);
    m.delta            = jm.value("delta", 0.0f);
    m.weight           = jm.value("weight", 0.0f);
    m.same_clause      = jm.value("same_clause", false);
    if (!std::isfinite(m.min_score) || m.min_score < -1.0f || m.min_score > 1.0f ||
        !std::isfinite(m.delta) || !std::isfinite(m.weight)) {
        throw std::runtime_error(intent_key + ": nilai numerik modulator tidak valid");
    }
    if (m.source == ModulatorSource::State) {
        m.state_op = jm.contains("op") ? parse_op(jm["op"].get<std::string>()) : StateOp::Eq;
        if (m.state_op != StateOp::Exists && m.state_op != StateOp::NotExists) {
            if (!jm.contains("value")) throw std::runtime_error(intent_key + ": modulator state butuh 'value'");
            m.state_value = value_to_string(jm["value"]);
        }
    }
    return m;
}

void build_and_validate_graph(IntentDefinitionSet& set) {
    const size_t n = set.intents.size();
    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0; i < n; ++i) index[set.intents[i].key] = i;

    // Validasi referensi modulator (hubungan dua arah A <-> B diizinkan, self-ref ditolak)
    for (size_t i = 0; i < n; ++i) {
        for (const auto& m : set.intents[i].modulators) {
            if (m.source != ModulatorSource::Intent) continue;
            auto it = index.find(m.key);
            if (it == index.end()) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' modulator mereferensikan intent tidak dikenal: '" + m.key + "'");
            }
            if (it->second == i) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' modulator mereferensikan dirinya sendiri");
            }
        }
    }

    std::vector<std::set<size_t>>   deps(n);
    std::vector<std::vector<size_t>> rev(n);
    std::vector<int> indeg(n, 0);

    for (size_t i = 0; i < n; ++i) {
        for (const auto& c : set.intents[i].trigger.conditions) {
            if (c.source != ConditionSource::Intent) continue;
            auto it = index.find(c.key);
            if (it == index.end()) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' mereferensikan intent tidak dikenal: '" + c.key + "'");
            }
            if (it->second == i) {
                throw std::runtime_error("intent '" + set.intents[i].key +
                    "' mereferensikan dirinya sendiri");
            }
            if (deps[i].insert(it->second).second) {
                rev[it->second].push_back(i);
                ++indeg[i];
            }
        }
    }

    std::set<size_t> ready;
    for (size_t i = 0; i < n; ++i)
        if (indeg[i] == 0) ready.insert(i);

    std::vector<int>    stage(n, 0);
    std::vector<size_t> order;
    order.reserve(n);

    while (!ready.empty()) {
        const size_t i = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(i);

        int s = 0;
        for (size_t d : deps[i]) s = std::max(s, stage[d] + 1);
        stage[i] = s;

        for (size_t dependent : rev[i])
            if (--indeg[dependent] == 0) ready.insert(dependent);
    }

    if (order.size() != n) {
        std::string cyclic;
        for (size_t i = 0; i < n; ++i)
            if (indeg[i] > 0) cyclic += set.intents[i].key + ", ";
        throw std::runtime_error("dependensi intent siklik: " + cyclic);
    }

    for (size_t i = 0; i < n; ++i) set.intents[i].stage = stage[i];
    set.evaluation_order = std::move(order);
}

IntentDefinitionSet parse_definitions_v5(const json& j) {
    static const std::set<std::string> kAllowedRoot = {
        "version", "phase_0_preprocess", "phase_1_classify",
        "phase_2_modulate", "phase_3_triggers", "phase_4_enrich"
    };
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (kAllowedRoot.count(it.key()) == 0) {
            throw std::runtime_error("version 5: field root tidak dikenal '" + it.key() +
                "' (gunakan phase_0_preprocess..phase_4_enrich)");
        }
    }

    IntentDefinitionSet set;
    set.calibration.centering = true;

    // [Phase 0] Preprocess
    if (j.contains("phase_0_preprocess")) {
        const auto& p0 = j["phase_0_preprocess"];
        if (!p0.is_object()) throw std::runtime_error("phase_0_preprocess harus object");
        for (const char* forbidden : {"intents", "calibration", "rules", "gates", "derived", "by_intent"}) {
            if (p0.contains(forbidden)) {
                throw std::runtime_error(std::string("phase_0_preprocess tidak boleh berisi '") + forbidden + "'");
            }
        }
        set.preprocessing = parse_preprocessing(p0);
    }

    std::unordered_map<std::string, size_t> index;
    std::set<std::string> phase1_keys;

    // [Phase 1] Classify
    if (j.contains("phase_1_classify")) {
        const auto& p1 = j["phase_1_classify"];
        if (!p1.is_object()) throw std::runtime_error("phase_1_classify harus object");
        for (const char* forbidden : {"trigger", "rules", "gates", "derived", "by_intent", "modulators"}) {
            if (p1.contains(forbidden)) {
                throw std::runtime_error(std::string("phase_1_classify tidak boleh berisi '") + forbidden + "'");
            }
        }
        if (p1.contains("defaults")) {
            const auto& d = p1["defaults"];
            if (!d.is_object()) throw std::runtime_error("phase_1_classify.defaults harus object");
            if (d.contains("modulation_passes")) {
                throw std::runtime_error("modulation_passes harus diatur di phase_2_modulate.passes");
            }
            set.default_threshold = d.value("threshold", 0.6f);
            set.default_top_k     = d.value("top_k", 3);
        }
        if (!std::isfinite(set.default_threshold) ||
            set.default_threshold < -1.0f || set.default_threshold > 1.0f) {
            throw std::runtime_error("phase_1_classify.defaults.threshold harus di rentang [-1, 1]");
        }
        if (set.default_top_k < 1) {
            throw std::runtime_error("phase_1_classify.defaults.top_k harus >= 1");
        }
        if (p1.contains("calibration")) {
            const auto& jc = p1["calibration"];
            if (!jc.is_object()) throw std::runtime_error("phase_1_classify.calibration harus object");
            set.calibration.centering = jc.value("centering", true);
            if (jc.contains("background_examples")) {
                if (!jc["background_examples"].is_array()) {
                    throw std::runtime_error("calibration.background_examples harus array");
                }
                for (const auto& b : jc["background_examples"]) {
                    if (!b.is_string() || b.get<std::string>().empty()) {
                        throw std::runtime_error("calibration.background_examples harus string non-empty");
                    }
                    set.calibration.background_examples.push_back(b.get<std::string>());
                }
            }
        }
        if (p1.contains("clause_attention")) {
            set.calibration.centering = p1.contains("calibration") ? set.calibration.centering : true;
            set.clause_attention = parse_clause_attention(p1["clause_attention"]);
        }
        if (p1.contains("intents")) {
            if (!p1["intents"].is_array()) throw std::runtime_error("phase_1_classify.intents harus array");
            for (const auto& ji : p1["intents"]) {
                if (!ji.is_object()) throw std::runtime_error("item phase_1_classify.intents harus object");
                IntentDefinition def;
                def.key = ji.value("key", "");
                if (def.key.empty()) throw std::runtime_error("phase_1_classify.intents: intent tanpa 'key'");
                if (index.count(def.key)) {
                    throw std::runtime_error("key intent duplikat: '" + def.key + "'");
                }
                for (const char* forbidden : {"trigger", "modulators", "state_enrichment"}) {
                    if (ji.contains(forbidden)) {
                        throw std::runtime_error("phase_1_classify '" + def.key +
                            "' tidak boleh berisi '" + forbidden + "' (pisahkan ke phase-nya)");
                    }
                }
                if (!ji.contains("examples") || !ji["examples"].is_array() || ji["examples"].empty()) {
                    throw std::runtime_error("phase_1_classify '" + def.key + "' wajib punya 'examples' non-empty");
                }
                for (const auto& e : ji["examples"]) {
                    if (!e.is_string() || e.get<std::string>().empty()) {
                        throw std::runtime_error(def.key + ": example harus string non-empty");
                    }
                    def.examples.push_back(e.get<std::string>());
                }
                if (ji.contains("negative_examples")) {
                    if (!ji["negative_examples"].is_array()) {
                        throw std::runtime_error(def.key + ": negative_examples harus array");
                    }
                    for (const auto& e : ji["negative_examples"]) {
                        if (!e.is_string() || e.get<std::string>().empty()) {
                            throw std::runtime_error(def.key + ": negative_example harus string non-empty");
                        }
                        def.negative_examples.push_back(e.get<std::string>());
                    }
                }
                def.role      = ji.value("role", "domain");
                def.parent    = ji.value("parent", "");
                def.threshold = ji.value("threshold", set.default_threshold);
                if (!std::isfinite(def.threshold) || def.threshold < -1.0f || def.threshold > 1.0f) {
                    throw std::runtime_error(def.key + ": threshold harus di rentang [-1, 1]");
                }
                if (ji.contains("metadata")) {
                    def.metadata = parse_string_map(ji["metadata"], def.key + ".metadata");
                }
                index[def.key] = set.intents.size();
                phase1_keys.insert(def.key);
                set.intents.push_back(std::move(def));
            }
        }
    }

    // [Phase 3] Triggers (diparse sebelum Phase 2 divalidasi penuh agar stage-0 derived dikenali)
    if (j.contains("phase_3_triggers")) {
        const auto& p3 = j["phase_3_triggers"];
        if (!p3.is_object()) throw std::runtime_error("phase_3_triggers harus object");
        std::set<std::string> gated_targets;
        if (p3.contains("gates")) {
            if (!p3["gates"].is_array()) throw std::runtime_error("phase_3_triggers.gates harus array");
            for (const auto& jg : p3["gates"]) {
                if (!jg.is_object()) throw std::runtime_error("item phase_3_triggers.gates harus object");
                const std::string target = jg.value("target", "");
                if (target.empty()) throw std::runtime_error("phase_3_triggers.gates: item tanpa 'target'");
                if (!phase1_keys.count(target)) {
                    throw std::runtime_error("phase_3_triggers.gates: target '" + target +
                        "' tidak ada di phase_1_classify.intents");
                }
                if (!gated_targets.insert(target).second) {
                    throw std::runtime_error("phase_3_triggers.gates: target duplikat '" + target + "'");
                }
                StateTrigger trig;
                const std::string match = jg.value("match", "all");
                if (match != "all" && match != "any") {
                    throw std::runtime_error("gate '" + target + "': match harus 'all' atau 'any'");
                }
                trig.match_any = (match == "any");
                if (!jg.contains("conditions") || !jg["conditions"].is_array() || jg["conditions"].empty()) {
                    throw std::runtime_error("gate '" + target + "': conditions wajib non-empty");
                }
                for (const auto& jc : jg["conditions"]) {
                    trig.conditions.push_back(parse_condition(jc, target));
                }
                set.intents[index[target]].trigger = std::move(trig);
            }
        }
        if (p3.contains("derived")) {
            if (!p3["derived"].is_array()) throw std::runtime_error("phase_3_triggers.derived harus array");
            for (const auto& jd : p3["derived"]) {
                if (!jd.is_object()) throw std::runtime_error("item phase_3_triggers.derived harus object");
                IntentDefinition def;
                def.key = jd.value("key", "");
                if (def.key.empty()) throw std::runtime_error("phase_3_triggers.derived: item tanpa 'key'");
                if (index.count(def.key)) {
                    throw std::runtime_error("key intent duplikat: '" + def.key + "'");
                }
                for (const char* forbidden : {"examples", "negative_examples", "modulators", "state_enrichment"}) {
                    if (jd.contains(forbidden)) {
                        throw std::runtime_error("phase_3_triggers.derived '" + def.key +
                            "' tidak boleh berisi '" + forbidden + "'");
                    }
                }
                const std::string match = jd.value("match", "all");
                if (match != "all" && match != "any") {
                    throw std::runtime_error("derived '" + def.key + "': match harus 'all' atau 'any'");
                }
                def.trigger.match_any = (match == "any");
                if (!jd.contains("conditions") || !jd["conditions"].is_array() || jd["conditions"].empty()) {
                    throw std::runtime_error("derived '" + def.key + "': conditions wajib non-empty");
                }
                for (const auto& jc : jd["conditions"]) {
                    def.trigger.conditions.push_back(parse_condition(jc, def.key));
                }
                def.role      = jd.value("role", "state");
                def.parent    = jd.value("parent", "");
                def.threshold = 0.0f;
                if (jd.contains("metadata")) {
                    def.metadata = parse_string_map(jd["metadata"], def.key + ".metadata");
                }
                index[def.key] = set.intents.size();
                set.intents.push_back(std::move(def));
            }
        }
    }

    // [Phase 2] Modulate
    if (j.contains("phase_2_modulate")) {
        const auto& p2 = j["phase_2_modulate"];
        if (!p2.is_object()) throw std::runtime_error("phase_2_modulate harus object");
        set.modulation_passes = p2.value("passes", 1);
        if (set.modulation_passes < 1 || set.modulation_passes > 5) {
            throw std::runtime_error("phase_2_modulate.passes harus di rentang [1, 5]");
        }
        if (p2.contains("rules")) {
            if (!p2["rules"].is_array()) throw std::runtime_error("phase_2_modulate.rules harus array");
            for (const auto& jr : p2["rules"]) {
                if (!jr.is_object()) throw std::runtime_error("item phase_2_modulate.rules harus object");
                if (!jr.contains("from") || !jr["from"].is_object()) {
                    throw std::runtime_error("phase_2_modulate.rules: 'from' (object) wajib ada");
                }
                if (!jr.contains("to")) {
                    throw std::runtime_error("phase_2_modulate.rules: 'to' wajib ada");
                }
                IntentModulator base = parse_modulator(jr["from"], "phase_2_modulate");
                base.delta       = jr.value("delta", 0.0f);
                base.weight      = jr.value("weight", 0.0f);
                base.same_clause = jr.value("same_clause", false);
                if (!std::isfinite(base.delta) || !std::isfinite(base.weight)) {
                    throw std::runtime_error("phase_2_modulate: delta/weight tidak valid");
                }
                if (base.source == ModulatorSource::State && (base.same_clause || base.weight != 0.0f)) {
                    throw std::runtime_error("phase_2_modulate: source 'state' tidak mendukung same_clause/weight");
                }
                std::vector<std::string> targets;
                if (jr["to"].is_string()) {
                    const std::string t = jr["to"].get<std::string>();
                    if (t.empty()) throw std::runtime_error("phase_2_modulate: 'to' tidak boleh kosong");
                    targets.push_back(t);
                } else if (jr["to"].is_array() && !jr["to"].empty()) {
                    for (const auto& jt : jr["to"]) {
                        if (!jt.is_string() || jt.get<std::string>().empty()) {
                            throw std::runtime_error("phase_2_modulate: elemen 'to' harus string non-empty");
                        }
                        targets.push_back(jt.get<std::string>());
                    }
                } else {
                    throw std::runtime_error("phase_2_modulate: 'to' harus string atau array non-empty");
                }
                for (const auto& target : targets) {
                    if (!phase1_keys.count(target)) {
                        throw std::runtime_error("phase_2_modulate: target '" + target +
                            "' harus merupakan intent di phase_1_classify");
                    }
                    set.intents[index[target]].modulators.push_back(base);
                }
            }
        }
    }

    // [Phase 4] Enrich
    if (j.contains("phase_4_enrich")) {
        const auto& p4 = j["phase_4_enrich"];
        if (!p4.is_object()) throw std::runtime_error("phase_4_enrich harus object");
        set.emit_diagnostics = p4.value("emit_diagnostics", true);
        if (p4.contains("by_intent")) {
            if (!p4["by_intent"].is_object()) throw std::runtime_error("phase_4_enrich.by_intent harus object");
            for (auto it = p4["by_intent"].begin(); it != p4["by_intent"].end(); ++it) {
                auto idx_it = index.find(it.key());
                if (idx_it == index.end()) {
                    throw std::runtime_error("phase_4_enrich.by_intent: intent tidak dikenal '" + it.key() + "'");
                }
                set.intents[idx_it->second].state_enrichment =
                    parse_string_map(it.value(), "phase_4_enrich.by_intent." + it.key());
            }
        }
    }

    if (set.intents.empty()) {
        throw std::runtime_error("version 5: minimal harus mendefinisikan intent di phase_1_classify atau phase_3_triggers.derived");
    }

    build_and_validate_graph(set);

    // Modulator intent hanya boleh memakai intent Phase 1 atau derived stage 0 (state-only).
    for (const auto& def : set.intents) {
        for (const auto& m : def.modulators) {
            if (m.source != ModulatorSource::Intent) continue;
            const auto& src_def = set.intents[index[m.key]];
            if (!src_def.has_text() && src_def.stage > 0) {
                throw std::runtime_error("phase_2_modulate: sumber '" + m.key +
                    "' adalah derived intent stage > 0; hanya intent phase_1 atau derived stage 0 yang didukung");
            }
        }
    }
    return set;
}

} // namespace

// =============================================================================
// EVALUASI
// =============================================================================
bool evaluate_condition(const TriggerCondition& c, const SystemState& s, const ActivationMap& act) {
    if (c.source == ConditionSource::Intent) {
        auto it = act.find(c.key);
        const bool accepted = (it != act.end()) && it->second.accepted;
        if (c.op == StateOp::Active)    return accepted && it->second.score >= c.min_score;
        if (c.op == StateOp::NotActive) return !accepted;
        return false;
    }

    const bool has = s.has(c.key);
    if (c.op == StateOp::Exists)    return has;
    if (c.op == StateOp::NotExists) return !has;
    // "ne" terhadap state yang tidak ada bernilai true (nilai default != c.value).
    if (!has) return c.op == StateOp::Ne;

    const std::string v = s.get_string(c.key);
    double a = 0.0, b = 0.0;
    const bool numeric = as_number(v, a) && as_number(c.value, b);

    switch (c.op) {
        case StateOp::Eq:       return numeric ? (a == b) : (v == c.value);
        case StateOp::Ne:       return numeric ? (a != b) : (v != c.value);
        case StateOp::Gt:       return numeric && a >  b;
        case StateOp::Ge:       return numeric && a >= b;
        case StateOp::Lt:       return numeric && a <  b;
        case StateOp::Le:       return numeric && a <= b;
        case StateOp::Contains: return v.find(c.value) != std::string::npos;
        default:                return false;
    }
}

bool evaluate_trigger(const StateTrigger& t, const SystemState& s, const ActivationMap& act) {
    if (t.empty()) return false;
    if (t.match_any) {
        for (const auto& c : t.conditions)
            if (evaluate_condition(c, s, act)) return true;
        return false;
    }
    for (const auto& c : t.conditions)
        if (!evaluate_condition(c, s, act)) return false;
    return true;
}

bool evaluate_condition(const TriggerCondition& c, const SystemState& s) {
    static const ActivationMap kEmpty;
    return evaluate_condition(c, s, kEmpty);
}
bool evaluate_trigger(const StateTrigger& t, const SystemState& s) {
    static const ActivationMap kEmpty;
    return evaluate_trigger(t, s, kEmpty);
}

// =============================================================================
// DEFINITION SET
// =============================================================================
const IntentDefinition* IntentDefinitionSet::find(const std::string& key) const {
    for (const auto& d : intents)
        if (d.key == key) return &d;
    return nullptr;
}

IntentDefinitionSet parse_definitions(const std::string& json_text) {
    json j = json::parse(json_text);
    if (!j.is_object()) throw std::runtime_error("root harus object");

    const int version = j.value("version", 3);
    if (version == 5) {
        return parse_definitions_v5(j);
    }
    if (version != 2 && version != 3 && version != 4) {
        throw std::runtime_error("version skema harus 2, 3, 4, atau 5");
    }

    IntentDefinitionSet set;
    set.calibration.centering = (version >= 4);
    if (j.contains("defaults")) {
        const auto& d = j["defaults"];
        set.default_threshold = d.value("threshold", 0.6f);
        set.default_top_k     = d.value("top_k", 3);
        set.modulation_passes = d.value("modulation_passes", 1);
    }
    if (!std::isfinite(set.default_threshold) ||
        set.default_threshold < -1.0f || set.default_threshold > 1.0f) {
        throw std::runtime_error("defaults.threshold harus di rentang [-1, 1]");
    }
    if (set.default_top_k < 1) throw std::runtime_error("defaults.top_k harus >= 1");
    if (set.modulation_passes < 1 || set.modulation_passes > 5) {
        throw std::runtime_error("defaults.modulation_passes harus di rentang [1, 5]");
    }

    if (j.contains("preprocessing")) {
        set.preprocessing = parse_preprocessing(j["preprocessing"]);
    }
    if (j.contains("calibration")) {
        const auto& jc = j["calibration"];
        if (!jc.is_object()) throw std::runtime_error("calibration harus object");
        set.calibration.centering = jc.value("centering", set.calibration.centering);
        if (jc.contains("background_examples")) {
            for (const auto& b : jc["background_examples"]) {
                if (!b.is_string() || b.get<std::string>().empty()) {
                    throw std::runtime_error("calibration.background_examples harus string non-empty");
                }
                set.calibration.background_examples.push_back(b.get<std::string>());
            }
        }
    }
    if (j.contains("clause_attention")) {
        set.clause_attention = parse_clause_attention(j["clause_attention"]);
    }

    if (!j.contains("intents") || !j["intents"].is_array()) {
        throw std::runtime_error("field 'intents' (array) wajib ada");
    }

    std::set<std::string> seen;
    for (const auto& ji : j["intents"]) {
        IntentDefinition def;
        def.key = ji.value("key", "");
        if (def.key.empty()) throw std::runtime_error("intent tanpa 'key'");
        if (!seen.insert(def.key).second) {
            throw std::runtime_error("key intent duplikat: '" + def.key + "'");
        }

        def.role = ji.value("role", "domain");
        if (ji.contains("examples")) {
            if (!ji["examples"].is_array()) {
                throw std::runtime_error(def.key + ": examples harus array");
            }
            for (const auto& e : ji["examples"]) {
                if (!e.is_string() || e.get<std::string>().empty()) {
                    throw std::runtime_error(def.key + ": example harus string non-empty");
                }
                def.examples.push_back(e.get<std::string>());
            }
        }
        if (ji.contains("negative_examples")) {
            if (!ji["negative_examples"].is_array()) {
                throw std::runtime_error(def.key + ": negative_examples harus array");
            }
            for (const auto& e : ji["negative_examples"]) {
                if (!e.is_string() || e.get<std::string>().empty()) {
                    throw std::runtime_error(def.key + ": negative_example harus string non-empty");
                }
                def.negative_examples.push_back(e.get<std::string>());
            }
        }
        if (ji.contains("modulators")) {
            if (!ji["modulators"].is_array()) {
                throw std::runtime_error(def.key + ": modulators harus array");
            }
            for (const auto& jm : ji["modulators"]) {
                def.modulators.push_back(parse_modulator(jm, def.key));
            }
        }

        if (ji.contains("trigger")) {
            const auto& jt = ji["trigger"];
            const std::string match = jt.value("match", "all");
            if (match != "all" && match != "any") {
                throw std::runtime_error(def.key + ": trigger.match harus 'all' atau 'any'");
            }
            def.trigger.match_any = (match == "any");
            if (!jt.contains("conditions") || !jt["conditions"].is_array() ||
                jt["conditions"].empty()) {
                throw std::runtime_error(def.key + ": trigger.conditions wajib non-empty");
            }
            for (const auto& jc : jt["conditions"]) {
                def.trigger.conditions.push_back(parse_condition(jc, def.key));
            }
        }

        if (!def.has_text() && !def.has_trigger()) {
            throw std::runtime_error(def.key + ": intent wajib punya 'examples' atau 'trigger'");
        }

        const float def_threshold = def.has_text() ? set.default_threshold : 0.0f;
        def.threshold = ji.value("threshold", def_threshold);
        if (!std::isfinite(def.threshold) || def.threshold < -1.0f || def.threshold > 1.0f) {
            throw std::runtime_error(def.key + ": threshold harus di rentang [-1, 1]");
        }

        def.parent = ji.value("parent", "");
        if (ji.contains("metadata")) {
            def.metadata = parse_string_map(ji["metadata"], def.key + ".metadata");
        }
        if (ji.contains("state_enrichment")) {
            def.state_enrichment =
                parse_string_map(ji["state_enrichment"], def.key + ".state_enrichment");
        }

        set.intents.push_back(std::move(def));
    }

    // =========================================================================
    // GRAF DEPENDENSI INTENT → validasi + topological sort + hitung stage
    // =========================================================================
    build_and_validate_graph(set);
    return set;
}

IntentDefinitionSet load_definitions_from_json(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("tidak bisa membuka file definisi: " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    try {
        return parse_definitions(ss.str());
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

} // namespace simulacrum::intent
````

## File: src/intent_recognizer.cpp
````cpp
#include "intent-injector/intent_recognizer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace simulacrum::intent {

namespace {

void truncate_top_k(std::vector<IntentMatch>& matches, int k) {
    if (k <= 0 || matches.size() <= static_cast<size_t>(k)) return;
    std::vector<IntentMatch> filtered;
    filtered.reserve(static_cast<size_t>(k));
    for (const auto& m : matches) {
        if (m.accepted && filtered.size() < static_cast<size_t>(k)) filtered.push_back(m);
    }
    for (const auto& m : matches) {
        if (!m.accepted && filtered.size() < static_cast<size_t>(k)) filtered.push_back(m);
    }
    std::sort(filtered.begin(), filtered.end(),
              [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    matches = std::move(filtered);
}

ClauseIntentResult evaluate_unit_clause(
        const IntentDefinitionSet& defs,
        const StateEnricher& enricher,
        const std::unordered_map<std::string, size_t>& def_idx,
        const ClauseInfo& clause,
        size_t clause_pos,
        size_t order,
        const std::map<std::string, std::string>& effective_cues,
        const std::vector<ClauseAttentionLink>& attentions,
        const SystemState& base_state,
        const IntentClassifier::ClassificationOutput& cls,
        bool has_text_matches,
        int top_k) {
    ClauseIntentResult cr;
    cr.clause_index = clause.index;
    cr.order        = order;
    cr.raw_text     = clause.raw_text;
    cr.clean_text   = clause.clean_text;
    cr.is_question  = clause.is_question;
    cr.cues         = effective_cues;
    cr.attentions   = attentions;

    SystemState unit_state = base_state;
    for (const auto& [ck, cv] : effective_cues) {
        if (!unit_state.has(ck)) unit_state.set(ck, cv);
    }

    const size_t n = defs.intents.size();
    ActivationMap act;
    for (const auto& def : defs.intents) act.emplace(def.key, IntentActivation{});

    if (has_text_matches) {
        for (const auto& def : defs.intents) {
            if (!def.has_text()) continue;
            auto sit = cls.per_clause_scores.find(def.key);
            if (sit == cls.per_clause_scores.end() || clause_pos >= sit->second.size()) continue;
            const float cal_s = sit->second[clause_pos];
            float raw_s = cal_s;
            auto rit = cls.per_clause_raw_scores.find(def.key);
            if (rit != cls.per_clause_raw_scores.end() && clause_pos < rit->second.size()) {
                raw_s = rit->second[clause_pos];
            }
            IntentMatch m;
            m.key            = def.key;
            m.raw_score      = raw_s;
            m.base_score     = cal_s;
            m.score          = cal_s;
            m.threshold      = def.threshold;
            m.accepted       = (cal_s >= def.threshold);
            m.source         = IntentSource::Text;
            m.role           = def.role;
            m.matched_clause = static_cast<int>(clause.index);
            m.metadata       = def.metadata;
            cr.matches.push_back(std::move(m));
        }
        std::sort(cr.matches.begin(), cr.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    std::unordered_map<std::string, size_t> match_idx;
    for (size_t i = 0; i < cr.matches.size(); ++i) match_idx[cr.matches[i].key] = i;

    std::vector<bool> stage0_state_fires(n, false);
    for (size_t i = 0; i < n; ++i) {
        const auto& def = defs.intents[i];
        if (!def.has_text() && def.has_trigger() && def.stage == 0) {
            const bool fires = evaluate_trigger(def.trigger, unit_state, act);
            stage0_state_fires[i] = fires;
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    bool has_modulators = false;
    for (const auto& def : defs.intents) {
        if (!def.modulators.empty()) { has_modulators = true; break; }
    }
    if (has_modulators && !cr.matches.empty()) {
        std::vector<float> cur_score(n, 0.0f);
        for (size_t i = 0; i < n; ++i) {
            const auto& def = defs.intents[i];
            auto mit = match_idx.find(def.key);
            if (mit != match_idx.end()) cur_score[i] = cr.matches[mit->second].base_score;
            else if (!def.has_text() && def.stage == 0 && stage0_state_fires[i]) cur_score[i] = 1.0f;
        }
        for (int pass = 0; pass < defs.modulation_passes; ++pass) {
            const std::vector<float> prev_score = cur_score;
            for (size_t i = 0; i < n; ++i) {
                const auto& def = defs.intents[i];
                auto mit = match_idx.find(def.key);
                if (mit == match_idx.end() || def.modulators.empty()) continue;
                float total_delta = 0.0f;
                std::vector<ScoreAdjustment> adjs;
                for (const auto& mod : def.modulators) {
                    if (mod.source == ModulatorSource::Intent) {
                        auto sit = def_idx.find(mod.key);
                        if (sit == def_idx.end()) continue;
                        const size_t s_idx = sit->second;
                        if (mod.same_clause && !defs.intents[s_idx].has_text()) continue;
                        const float src_s = prev_score[s_idx];
                        if (src_s < mod.min_score) continue;
                        if (mod.require_accepted && src_s < defs.intents[s_idx].threshold) continue;
                        const float contrib = mod.delta + mod.weight * src_s;
                        total_delta += contrib;
                        adjs.push_back({mod.key, "intent", contrib});
                    } else {
                        TriggerCondition tc{mod.key, mod.state_op, mod.state_value, ConditionSource::State, 0.0f};
                        if (evaluate_condition(tc, unit_state, act)) {
                            total_delta += mod.delta;
                            adjs.push_back({mod.key, "state", mod.delta});
                        }
                    }
                }
                cur_score[i] = std::max(-1.0f, std::min(1.0f, cr.matches[mit->second].base_score + total_delta));
                if (pass + 1 == defs.modulation_passes) {
                    auto& m = cr.matches[mit->second];
                    m.score       = cur_score[i];
                    m.accepted    = (m.score >= def.threshold);
                    m.adjustments = std::move(adjs);
                }
            }
        }
        std::sort(cr.matches.begin(), cr.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    for (auto& m : cr.matches) {
        const IntentDefinition* def = defs.find(m.key);
        m.stage = def ? def->stage : 0;
        if (def && !def->has_trigger()) act[m.key] = IntentActivation{m.accepted, m.score};
    }

    for (size_t idx : defs.evaluation_order) {
        const auto& def = defs.intents[idx];
        if (!def.has_trigger()) continue;
        const bool fires = (!def.has_text() && def.stage == 0)
                               ? stage0_state_fires[idx]
                               : evaluate_trigger(def.trigger, unit_state, act);
        if (def.has_text()) {
            IntentMatch* m = nullptr;
            for (auto& x : cr.matches)
                if (x.key == def.key) { m = &x; break; }
            if (m) {
                if (!fires)           m->accepted = false;
                else if (m->accepted) m->source   = IntentSource::Hybrid;
                act[def.key] = IntentActivation{m->accepted, m->score};
            } else {
                act[def.key] = IntentActivation{false, 0.0f};
            }
        } else {
            if (fires) {
                IntentMatch m;
                m.key = def.key; m.raw_score = 1.0f; m.base_score = 1.0f; m.score = 1.0f;
                m.threshold = def.threshold; m.accepted = true; m.source = IntentSource::State;
                m.role = def.role; m.metadata = def.metadata; m.stage = def.stage;
                cr.state_matches.push_back(std::move(m));
            }
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    std::sort(cr.state_matches.begin(), cr.state_matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) {
                  if (a.stage != b.stage) return a.stage > b.stage;
                  return a.key < b.key;
              });

    std::vector<IntentMatch> accepted;
    for (const auto& m : cr.matches)       if (m.accepted) accepted.push_back(m);
    for (const auto& m : cr.state_matches) accepted.push_back(m);
    if (!accepted.empty()) {
        cr.primary_intent = accepted.front().key;
        cr.confidence     = accepted.front().score;
    }
    cr.state = enricher.enrich(accepted, unit_state);
    truncate_top_k(cr.matches, top_k);
    return cr;
}

} // namespace

IntentRecognizer::IntentRecognizer(EmbeddingAdapter::Ptr adapter,
                                   std::shared_ptr<const IntentDefinitionSet> defs)
    : adapter_(std::move(adapter)), defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
    classifier_ = std::make_shared<IntentClassifier>(adapter_, defs_);
    enricher_   = std::make_shared<StateEnricher>(defs_);
    top_k_.store(defs_->default_top_k, std::memory_order_relaxed);
}

bool IntentRecognizer::build_prototypes(std::string* error_out) {
    return classifier_->build_prototypes(error_out);
}
bool IntentRecognizer::save_prototypes(const std::string& path) const {
    return classifier_->save_prototypes(path);
}
bool IntentRecognizer::load_prototypes(const std::string& path) {
    return classifier_->load_prototypes(path);
}

IntentResult IntentRecognizer::last_result() const {
    std::lock_guard<std::mutex> lock(last_mutex_);
    return last_;
}

IntentResult IntentRecognizer::process(const IntentQuery& query) {
    const auto t0 = std::chrono::steady_clock::now();
    IntentResult r;
    const bool is_enabled = enabled_.load(std::memory_order_acquire);
    r.enabled = is_enabled;
    r.state   = query.state;

    if (!is_enabled) {
        r.status = IntentStatus::Disabled;
        r.mode   = "disabled";
        std::lock_guard<std::mutex> lock(last_mutex_);
        last_ = r;
        return r;
    }

    // [0] Pre-filter Tahap 1: pemecahan klausa + ekstraksi cue (SPOK/role cues)
    SystemState working_state = query.state;
    if (query.has_text()) {
        TextPreprocessor prep(defs_->preprocessing);
        r.clauses = prep.process(query.text);
        for (const auto& cl : r.clauses) {
            for (const auto& [ck, cv] : cl.extracted_cues) {
                if (!working_state.has(ck)) working_state.set(ck, cv);
            }
        }
    }

    r.mode = query.has_text()
                 ? (query.has_state() ? "hybrid" : "text")
                 : (query.has_state() ? "state" : "none");

    const int k = query.top_k > 0 ? query.top_k : top_k_.load(std::memory_order_acquire);

    // Semua intent mulai dengan status "tidak aktif".
    ActivationMap act;
    for (const auto& def : defs_->intents) act.emplace(def.key, IntentActivation{});

    bool has_text_intents = false;
    for (const auto& def : defs_->intents) {
        if (def.has_text()) { has_text_intents = true; break; }
    }

    // [1] Klasifikasi teks (tahap 0) — skor seluruh kandidat sebelum gate & top-K
    IntentClassifier::ClassificationOutput cls;
    if (query.has_text() && has_text_intents) {
        if (!adapter_ || !adapter_->ready()) {
            r.status = IntentStatus::NotReady;
            r.error_message = "embedding adapter belum siap; jalur teks dilewati";
        } else if (!classifier_->has_prototypes()) {
            r.status = IntentStatus::NotReady;
            r.error_message = "prototype intent teks belum dibangun; jalur teks dilewati";
        } else {
            cls = classifier_->classify_clauses(r.clauses, 0);
            r.matches = std::move(cls.matches);
            if (r.matches.empty()) {
                r.status = IntentStatus::EmbeddingFailed;
                r.error_message = "embedding query gagal";
            }
        }
    }

    const size_t n = defs_->intents.size();
    std::unordered_map<std::string, size_t> def_idx;
    def_idx.reserve(n);
    for (size_t i = 0; i < n; ++i) def_idx[defs_->intents[i].key] = i;

    std::unordered_map<std::string, size_t> match_idx;
    for (size_t i = 0; i < r.matches.size(); ++i) match_idx[r.matches[i].key] = i;

    // [1.5] Evaluasi awal state-only stage 0 agar bisa memodulasi intent teks di [2]
    std::vector<bool> stage0_state_fires(n, false);
    for (size_t i = 0; i < n; ++i) {
        const auto& def = defs_->intents[i];
        if (!def.has_text() && def.has_trigger() && def.stage == 0) {
            const bool fires = evaluate_trigger(def.trigger, working_state, act);
            stage0_state_fires[i] = fires;
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    // [2] Modulasi sinkron (saling menguatkan & melemahkan antar-intent / state)
    bool has_modulators = false;
    for (const auto& def : defs_->intents) {
        if (!def.modulators.empty()) { has_modulators = true; break; }
    }
    if (has_modulators && !r.matches.empty()) {
        std::vector<float> cur_score(n, 0.0f);
        std::vector<int>   best_clause(n, -1);
        for (size_t i = 0; i < n; ++i) {
            const auto& def = defs_->intents[i];
            auto mit = match_idx.find(def.key);
            if (mit != match_idx.end()) {
                cur_score[i]   = r.matches[mit->second].base_score;
                best_clause[i] = r.matches[mit->second].matched_clause;
            } else if (!def.has_text() && def.stage == 0 && stage0_state_fires[i]) {
                cur_score[i] = 1.0f;
            }
        }

        for (int pass = 0; pass < defs_->modulation_passes; ++pass) {
            const std::vector<float> prev_score = cur_score;
            for (size_t i = 0; i < n; ++i) {
                const auto& def = defs_->intents[i];
                auto mit = match_idx.find(def.key);
                if (mit == match_idx.end() || def.modulators.empty()) continue;

                float total_delta = 0.0f;
                std::vector<ScoreAdjustment> adjs;
                for (const auto& mod : def.modulators) {
                    if (mod.source == ModulatorSource::Intent) {
                        auto sit = def_idx.find(mod.key);
                        if (sit == def_idx.end()) continue;
                        const size_t s_idx = sit->second;
                        float src_s = prev_score[s_idx];

                        if (mod.same_clause) {
                            const int tc = best_clause[i];
                            auto pit = cls.per_clause_scores.find(mod.key);
                            if (tc < 0 || pit == cls.per_clause_scores.end() ||
                                static_cast<size_t>(tc) >= pit->second.size()) {
                                continue;
                            }
                            src_s = pit->second[static_cast<size_t>(tc)];
                        }

                        if (src_s < mod.min_score) continue;
                        if (mod.require_accepted && src_s < defs_->intents[s_idx].threshold) continue;
                        const float contrib = mod.delta + mod.weight * src_s;
                        total_delta += contrib;
                        adjs.push_back({mod.key, "intent", contrib});
                    } else {
                        TriggerCondition tc{mod.key, mod.state_op, mod.state_value, ConditionSource::State, 0.0f};
                        if (evaluate_condition(tc, working_state, act)) {
                            total_delta += mod.delta;
                            adjs.push_back({mod.key, "state", mod.delta});
                        }
                    }
                }
                const float base = r.matches[mit->second].base_score;
                cur_score[i] = std::max(-1.0f, std::min(1.0f, base + total_delta));
                if (pass + 1 == defs_->modulation_passes) {
                    auto& m = r.matches[mit->second];
                    m.score       = cur_score[i];
                    m.accepted    = (m.score >= def.threshold);
                    m.adjustments = std::move(adjs);
                }
            }
        }
        std::sort(r.matches.begin(), r.matches.end(),
                  [](const IntentMatch& a, const IntentMatch& b) { return a.score > b.score; });
    }

    // Intent teks tanpa trigger langsung final; hybrid menunggu trigger-nya.
    for (auto& m : r.matches) {
        const IntentDefinition* def = defs_->find(m.key);
        m.stage = def ? def->stage : 0;
        if (def && !def->has_trigger()) {
            act[m.key] = IntentActivation{m.accepted, m.score};
        }
    }

    // [3] Evaluasi trigger dalam urutan topologis (dependensi sudah final).
    for (size_t idx : defs_->evaluation_order) {
        const auto& def = defs_->intents[idx];
        if (!def.has_trigger()) continue;

        const bool fires = (!def.has_text() && def.stage == 0)
                               ? stage0_state_fires[idx]
                               : evaluate_trigger(def.trigger, working_state, act);

        if (def.has_text()) {
            IntentMatch* m = nullptr;
            for (auto& x : r.matches)
                if (x.key == def.key) { m = &x; break; }

            if (m) {
                if (!fires)          m->accepted = false;
                else if (m->accepted) m->source  = IntentSource::Hybrid;
                act[def.key] = IntentActivation{m->accepted, m->score};
            } else {
                // Tidak masuk top-K / prototype gagal → tidak aktif.
                act[def.key] = IntentActivation{false, 0.0f};
            }
        } else {
            if (fires) {
                IntentMatch m;
                m.key       = def.key;
                m.raw_score  = 1.0f;
                m.base_score = 1.0f;
                m.score     = 1.0f;
                m.threshold = def.threshold;
                m.accepted  = true;
                m.source    = IntentSource::State;
                m.role       = def.role;
                m.metadata  = def.metadata;
                m.stage     = def.stage;
                r.state_matches.push_back(std::move(m));
            }
            act[def.key] = IntentActivation{fires, fires ? 1.0f : 0.0f};
        }
    }

    // State matches: paling spesifik (stage terdalam) dulu.
    std::sort(r.state_matches.begin(), r.state_matches.end(),
              [](const IntentMatch& a, const IntentMatch& b) {
                  if (a.stage != b.stage) return a.stage > b.stage;
                  return a.key < b.key;
              });

    // [3] Accepted: teks dulu (intent pengguna), lalu sinyal state.
    std::vector<IntentMatch> accepted;
    for (const auto& m : r.matches)
        if (m.accepted) accepted.push_back(m);
    for (const auto& m : r.state_matches)
        accepted.push_back(m);

    if (!accepted.empty()) {
        r.primary_intent = accepted.front().key;
        r.confidence     = accepted.front().score;
    }
    for (const auto& m : accepted)
        r.max_stage = std::max(r.max_stage, m.stage);

    // [4] Enrich (termasuk cue yang diekstrak). Enricher menerapkan stage terdalam lebih dulu.
    r.state = enricher_->enrich(accepted, working_state);

    // [4.5] Evaluasi berurutan per klausa (multi-question) dengan cue inheritance berbasis attention
    if (query.has_text() && !r.clauses.empty() && defs_->preprocessing.multi_question.evaluate_per_unit) {
        const size_t start_pos = (r.clauses.size() > 1 && r.clauses[0].is_full_text) ? 1 : 0;
        std::vector<std::map<std::string, std::string>> unit_cues(r.clauses.size());
        for (size_t c = start_pos; c < r.clauses.size(); ++c) {
            unit_cues[c] = r.clauses[c].extracted_cues;
        }
        if (defs_->clause_attention.enabled && defs_->clause_attention.inherit_cues &&
            cls.clause_attentions.size() == r.clauses.size()) {
            for (size_t c = start_pos; c < r.clauses.size(); ++c) {
                // Urutkan link berdasarkan bobot attention tertinggi; cue lokal tidak pernah ditimpa.
                auto links = cls.clause_attentions[c];
                std::sort(links.begin(), links.end(),
                          [](const ClauseAttentionLink& a, const ClauseAttentionLink& b) {
                              return a.weight > b.weight;
                          });
                for (const auto& link : links) {
                    if (link.weight < defs_->clause_attention.min_cue_attention) continue;
                    if (link.source_clause >= r.clauses.size()) continue;
                    for (const auto& [ck, cv] : r.clauses[link.source_clause].extracted_cues) {
                        if (unit_cues[c].find(ck) == unit_cues[c].end()) {
                            unit_cues[c].emplace(ck, cv);
                        }
                    }
                }
            }
        }

        const bool has_text_matches = !r.matches.empty();
        for (size_t c = start_pos; c < r.clauses.size(); ++c) {
            const auto& atts = (c < cls.clause_attentions.size())
                                   ? cls.clause_attentions[c]
                                   : std::vector<ClauseAttentionLink>{};
            r.clause_results.push_back(evaluate_unit_clause(
                *defs_, *enricher_, def_idx, r.clauses[c], c, c - start_pos,
                unit_cues[c], atts, query.state, cls, has_text_matches, k));
        }
    }

    // [5] Terapkan batas top-K SETELAH gate & dependensi dievaluasi,
    //     dengan memprioritaskan match yang accepted lalu urutan skor.
    truncate_top_k(r.matches, k);

    r.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    {
        std::lock_guard<std::mutex> lock(last_mutex_);
        last_ = r;
    }
    return r;
}

} // namespace simulacrum::intent
````

## File: src/runtime_embedding_adapter.cpp
````cpp
#include "intent-injector/runtime_embedding_adapter.hpp"

namespace simulacrum::intent {

RuntimeEmbeddingAdapter::RuntimeEmbeddingAdapter(engine::Runtime& runtime)
    : runtime_(&runtime) {}

bool RuntimeEmbeddingAdapter::initialize(const std::string& embedding_config_path) {
    std::lock_guard<std::mutex> init_lock(init_mutex_);

    // Probe sekali: validasi config + model, ambil identitas embedding.
    // Teks plain (tanpa prompt template) agar fingerprint preprocessing stabil.
    auto probe = runtime_->embed(embedding_config_path, std::string("probe"));
    if (!probe) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        ready_.store(false, std::memory_order_release);
        config_path_.clear();
        identity_ = {};
        return false;
    }

    {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        config_path_ = embedding_config_path;
        identity_    = probe.value.identity;
        ready_.store(true, std::memory_order_release);
    }
    return true;
}

bool RuntimeEmbeddingAdapter::ready() const {
    return ready_.load(std::memory_order_acquire);
}

int RuntimeEmbeddingAdapter::dimension() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return ready() ? identity_.dimension : 0;
}

std::string RuntimeEmbeddingAdapter::identity_fingerprint() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return ready() ? identity_.to_string() : std::string();
}

std::vector<float> RuntimeEmbeddingAdapter::embed(const std::string& text) {
    if (text.empty()) return {};
    std::string cfg;
    {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!ready_.load(std::memory_order_acquire)) return {};
        cfg = config_path_;
    }
    auto r = runtime_->embed(cfg, text);
    if (!r) return {};
    return std::move(r.value.values);
}

std::vector<std::vector<float>> RuntimeEmbeddingAdapter::embed_batch(
        const std::vector<std::string>& texts) {
    if (texts.empty()) return {};
    std::string cfg;
    {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!ready_.load(std::memory_order_acquire)) return {};
        cfg = config_path_;
    }

    engine::BatchEmbeddingRequest req;
    req.requests.reserve(texts.size());
    for (const auto& t : texts) {
        engine::EmbeddingRequest r;
        r.text = t;
        req.requests.push_back(std::move(r));
    }

    auto result = runtime_->embed_batch(cfg, req);
    if (!result) return {};

    std::vector<std::vector<float>> out(texts.size());
    for (const auto& item : result.value.items) {
        if (item.ok() && item.input_index < out.size()) {
            out[item.input_index] = item.embedding.values;
        }
    }
    return out;
}

} // namespace simulacrum::intent
````

## File: src/state_enricher.cpp
````cpp
#include "intent-injector/state_enricher.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace simulacrum::intent {

StateEnricher::StateEnricher(std::shared_ptr<const IntentDefinitionSet> defs)
    : defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
}

std::string StateEnricher::expand(const std::string& tpl,
                                  const IntentMatch& m,
                                  const SystemState& base) {
    std::string out;
    out.reserve(tpl.size());
    size_t i = 0;
    while (i < tpl.size()) {
        if (tpl[i] == '{') {
            const size_t close = tpl.find('}', i + 1);
            if (close != std::string::npos) {
                const std::string token = tpl.substr(i + 1, close - i - 1);
                if (token == "key")   { out += m.key; i = close + 1; continue; }
                if (token == "score") {
                    std::ostringstream oss;
                    oss << std::fixed << std::setprecision(3) << m.score;
                    out += oss.str();
                    i = close + 1;
                    continue;
                }
                if (token.rfind("state.", 0) == 0) {
                    out += base.get_string(token.substr(6));
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(tpl[i]);
        ++i;
    }
    return out;
}

SystemState StateEnricher::enrich(const std::vector<IntentMatch>& accepted,
                                  const SystemState& base) const {
    SystemState out = base;

    if (default_enabled_) {
        // Diagnostik mengikuti urutan primary (teks dulu).
        if (defs_->emit_diagnostics) {
            if (!accepted.empty()) {
                out.set("intent.primary",    accepted.front().key);
                out.set("intent.confidence", accepted.front().score);
                out.set("intent.count",      static_cast<int>(accepted.size()));
                out.set("intent.source",     intent_source_name(accepted.front().source));
            }
            for (const auto& m : accepted) {
                out.set("intent.has." + m.key, true);
            }
        }

        // Prioritas nilai: base_state menang → stage lebih DALAM menang →
        // dalam stage sama, urutan accepted (skor tertinggi / teks dulu) menang.
        std::vector<const IntentMatch*> ordered;
        ordered.reserve(accepted.size());
        for (const auto& m : accepted) ordered.push_back(&m);
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const IntentMatch* a, const IntentMatch* b) {
                             return a->stage > b->stage;
                         });

        for (const IntentMatch* m : ordered) {
            const IntentDefinition* def = defs_->find(m->key);
            if (!def) continue;
            for (const auto& [k, tpl] : def->state_enrichment) {
                if (!out.has(k)) out.set(k, expand(tpl, *m, base));
            }
        }
    }

    if (custom_) custom_(accepted, base, out);
    return out;
}

} // namespace simulacrum::intent
````

## File: src/text_preprocessor.cpp
````cpp
#include "intent-injector/text_preprocessor.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace simulacrum::intent {

namespace {

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string trim_ws(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string collapse_ws(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool in_ws = true;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!in_ws) {
                out.push_back(' ');
                in_ws = true;
            }
        } else {
            out.push_back(c);
            in_ws = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool is_word_separator(unsigned char c) {
    if (c >= 0x80) return false; // UTF-8 multibyte character -> part of word
    return !std::isalnum(c) && c != '_';
}

bool has_word_boundaries(const std::string& text, size_t pos, size_t len) {
    const bool left_ok  = (pos == 0) || is_word_separator(static_cast<unsigned char>(text[pos - 1]));
    const bool right_ok = (pos + len >= text.size()) ||
                          is_word_separator(static_cast<unsigned char>(text[pos + len]));
    return left_ok && right_ok;
}

bool is_clause_punctuation(const std::string& text, size_t pos, const std::string& delim) {
    if (delim.empty() || pos + delim.size() > text.size()) return false;
    if (text.compare(pos, delim.size(), delim) != 0) return false;
    // Titik dan koma hanya memisah klausa bila diikuti spasi/akhir string
    // agar nama file/angka (main.cpp, v1.2, 1,000) tidak terpotong.
    if (delim == "." || delim == ",") {
        const size_t after = pos + delim.size();
        return after >= text.size() || std::isspace(static_cast<unsigned char>(text[after]));
    }
    return true;
}

struct SplitSegment {
    std::string text;
    bool        ended_with_qmark = false;
};

std::vector<SplitSegment> split_by_delimiters(const std::string& text,
                                              const std::vector<std::string>& delims) {
    std::vector<std::string> sorted = delims;
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        bool is_qmark = false;
        for (const auto& d : sorted) {
            if (!d.empty() && is_clause_punctuation(text, i, d)) {
                matched_len = d.size();
                is_qmark = (d == "?");
                break;
            }
        }
        if (matched_len > 0) {
            std::string seg = trim_ws(text.substr(start, i - start));
            if (!seg.empty()) out.push_back({std::move(seg), is_qmark});
            i += matched_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), false});
    return out;
}

std::vector<SplitSegment> split_by_connectors(const SplitSegment& seg,
                                              const std::vector<std::string>& connectors) {
    if (connectors.empty()) return {seg};

    const std::string& text = seg.text;
    std::vector<std::string> sorted;
    sorted.reserve(connectors.size());
    for (const auto& c : connectors) {
        std::string lc = ascii_lower(trim_ws(c));
        if (!lc.empty()) sorted.push_back(std::move(lc));
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

    const std::string lower = ascii_lower(text);
    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        for (const auto& conn : sorted) {
            if (i + conn.size() <= lower.size() &&
                lower.compare(i, conn.size(), conn) == 0 &&
                has_word_boundaries(lower, i, conn.size())) {
                matched_len = conn.size();
                break;
            }
        }
        if (matched_len > 0) {
            std::string piece = trim_ws(text.substr(start, i - start));
            if (!piece.empty()) out.push_back({std::move(piece), false});
            i += matched_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), seg.ended_with_qmark});
    else if (!out.empty()) out.back().ended_with_qmark = seg.ended_with_qmark;
    return out;
}

std::vector<std::string> normalize_lower_sorted(const std::vector<std::string>& list) {
    std::vector<std::string> sorted;
    sorted.reserve(list.size());
    for (const auto& s : list) {
        std::string ls = ascii_lower(trim_ws(s));
        if (!ls.empty()) sorted.push_back(std::move(ls));
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    return sorted;
}

bool starts_with_word(const std::string& lower_text, const std::vector<std::string>& sorted_words) {
    for (const auto& w : sorted_words) {
        if (lower_text.size() >= w.size() &&
            lower_text.compare(0, w.size(), w) == 0 &&
            has_word_boundaries(lower_text, 0, w.size())) {
            return true;
        }
    }
    return false;
}

bool contains_word(const std::string& lower_text, const std::vector<std::string>& sorted_words) {
    for (const auto& w : sorted_words) {
        size_t pos = 0;
        while ((pos = lower_text.find(w, pos)) != std::string::npos) {
            if (has_word_boundaries(lower_text, pos, w.size())) return true;
            ++pos;
        }
    }
    return false;
}

std::vector<SplitSegment> split_question_conjunctions(const SplitSegment& seg,
                                                      const MultiQuestionConfig& mq) {
    if (!mq.enabled || mq.split_conjunctions.empty() || mq.question_markers.empty()) {
        return {seg};
    }
    const auto conjs   = normalize_lower_sorted(mq.split_conjunctions);
    const auto markers = normalize_lower_sorted(mq.question_markers);
    const std::string& text = seg.text;
    const std::string lower = ascii_lower(text);

    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        for (const auto& c : conjs) {
            if (i + c.size() <= lower.size() &&
                lower.compare(i, c.size(), c) == 0 &&
                has_word_boundaries(lower, i, c.size())) {
                matched_len = c.size();
                break;
            }
        }
        if (matched_len > 0) {
            const std::string lhs_raw   = trim_ws(text.substr(start, i - start));
            const std::string rhs_lower = trim_ws(lower.substr(i + matched_len));
            const std::string lhs_lower = ascii_lower(lhs_raw);
            const bool split_here = !lhs_raw.empty() && !rhs_lower.empty() &&
                (starts_with_word(rhs_lower, markers) ||
                 (contains_word(lhs_lower, markers) && contains_word(rhs_lower, markers)));
            if (split_here) {
                out.push_back({lhs_raw, false});
                i += matched_len;
                start = i;
                continue;
            }
        }
        ++i;
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), seg.ended_with_qmark});
    else if (!out.empty()) out.back().ended_with_qmark = seg.ended_with_qmark;
    return out;
}

std::string strip_leading_word(const std::string& text,
                               const std::vector<std::string>& sorted_leading,
                               size_t min_chars) {
    if (sorted_leading.empty()) return text;
    std::string cur = trim_ws(text);
    bool stripped = true;
    while (stripped) {
        stripped = false;
        const std::string lower = ascii_lower(cur);
        for (const auto& w : sorted_leading) {
            if (lower.size() > w.size() &&
                lower.compare(0, w.size(), w) == 0 &&
                has_word_boundaries(lower, 0, w.size())) {
                std::string rest = trim_ws(cur.substr(w.size()));
                if (rest.size() >= min_chars) {
                    cur = std::move(rest);
                    stripped = true;
                }
                break;
            }
        }
    }
    return cur;
}

void apply_cues(ClauseInfo& clause, const std::vector<CueRule>& cues) {
    clause.clean_text = clause.raw_text;
    if (cues.empty()) return;

    std::string working = clause.raw_text;
    for (const auto& rule : cues) {
        std::vector<std::string> pats;
        pats.reserve(rule.patterns.size());
        for (const auto& p : rule.patterns) {
            std::string lp = ascii_lower(trim_ws(p));
            if (!lp.empty()) pats.push_back(std::move(lp));
        }
        std::sort(pats.begin(), pats.end(),
                  [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

        std::string lower = ascii_lower(working);
        bool matched = false;
        for (const auto& pat : pats) {
            size_t pos = 0;
            while ((pos = lower.find(pat, pos)) != std::string::npos) {
                if (!has_word_boundaries(lower, pos, pat.size())) {
                    pos += 1;
                    continue;
                }
                matched = true;
                if (rule.strip_from_clause) {
                    working.replace(pos, pat.size(), " ");
                    lower.replace(pos, pat.size(), " ");
                } else {
                    pos += pat.size();
                }
            }
        }
        if (matched && !rule.key.empty()) {
            clause.extracted_cues[rule.key] = rule.value;
        }
    }
    std::string cleaned = collapse_ws(working);
    if (!cleaned.empty()) clause.clean_text = std::move(cleaned);
}

} // namespace

TextPreprocessor::TextPreprocessor(const PreprocessingConfig& cfg) : cfg_(cfg) {}

std::vector<ClauseInfo> TextPreprocessor::process(const std::string& text) const {
    const std::string trimmed = trim_ws(text);
    if (trimmed.empty()) return {};

    const auto qmarkers = normalize_lower_sorted(cfg_.multi_question.question_markers);
    const auto leading  = normalize_lower_sorted(cfg_.multi_question.strip_leading_conjunctions);

    std::vector<SplitSegment> parts;
    if (cfg_.clause_split.enabled || cfg_.multi_question.enabled) {
        const auto& delims = cfg_.clause_split.delimiters;
        auto first_pass = delims.empty()
            ? std::vector<SplitSegment>{{trimmed, false}}
            : split_by_delimiters(trimmed, delims);
        for (const auto& seg : first_pass) {
            auto sub = split_by_connectors(seg, cfg_.clause_split.connectors);
            for (const auto& s : sub) {
                auto qsub = split_question_conjunctions(s, cfg_.multi_question);
                for (auto& qp : qsub) {
                    if (parts.size() >= 1 && cfg_.multi_question.enabled) {
                        qp.text = strip_leading_word(qp.text, leading, cfg_.clause_split.min_clause_chars);
                    }
                    if (qp.text.size() >= cfg_.clause_split.min_clause_chars) {
                        parts.push_back(std::move(qp));
                    }
                }
            }
        }
        if (cfg_.clause_split.max_clauses > 0 && parts.size() > cfg_.clause_split.max_clauses) {
            const size_t keep = cfg_.clause_split.max_clauses;
            for (size_t i = keep; i < parts.size(); ++i) {
                parts[keep - 1].text += " " + parts[i].text;
                parts[keep - 1].ended_with_qmark = parts[keep - 1].ended_with_qmark || parts[i].ended_with_qmark;
            }
            parts.resize(keep);
        }
    }

    auto detect_question = [&](const SplitSegment& s) -> bool {
        if (s.ended_with_qmark || s.text.find('?') != std::string::npos) return true;
        return !qmarkers.empty() && contains_word(ascii_lower(s.text), qmarkers);
    };

    std::vector<ClauseInfo> out;
    if (parts.size() <= 1) {
        const SplitSegment single = parts.empty() ? SplitSegment{trimmed, trimmed.find('?') != std::string::npos} : parts[0];
        ClauseInfo full;
        full.index        = 0;
        full.raw_text     = single.text;
        full.is_full_text = true;
        full.is_question  = detect_question(single);
        apply_cues(full, cfg_.cues);
        out.push_back(std::move(full));
        return out;
    }

    if (cfg_.clause_split.include_full_text) {
        ClauseInfo full;
        full.index        = 0;
        full.raw_text     = trimmed;
        full.is_full_text = true;
        full.is_question  = detect_question({trimmed, trimmed.find('?') != std::string::npos});
        apply_cues(full, cfg_.cues);
        out.push_back(std::move(full));
    }
    for (auto& p : parts) {
        ClauseInfo c;
        c.index        = out.size();
        c.is_question  = detect_question(p);
        c.raw_text     = std::move(p.text);
        c.is_full_text = false;
        apply_cues(c, cfg_.cues);
        out.push_back(std::move(c));
    }
    return out;
}

} // namespace simulacrum::intent
````

## File: tests/test_integration.cpp
````cpp
// Integration test dengan runtime-engine + model EmbeddingGemma nyata.
// Auto-SKIP (exit 0) bila model tidak ditemukan.
// Env: LLAMA_SEED_EMBED_MODEL=/path/to/embedding.gguf
#include "intent-injector/intent_recognizer.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace simulacrum;
namespace fs = std::filesystem;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

std::string find_model() {
    if (const char* env = std::getenv("LLAMA_SEED_EMBED_MODEL")) {
        if (fs::is_regular_file(env)) return env;
    }
    for (const auto& dir : {"model", "./model", "../model",
                            "/storage/emulated/0/Documents/Simulacrum/model"}) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& e : fs::recursive_directory_iterator(dir, ec)) {
            if (!e.is_regular_file() || e.path().extension() != ".gguf") continue;
            std::string name = e.path().filename().string();
            std::transform(name.begin(), name.end(), name.begin(), ::tolower);
            if (name.find("embed") != std::string::npos) return e.path().string();
        }
    }
    return "";
}

} // namespace

int main() {
    const std::string model = find_model();
    if (model.empty()) {
        std::cout << "[SKIP] Model embedding tidak ditemukan. "
                     "Set LLAMA_SEED_EMBED_MODEL untuk menjalankan.\n";
        return 0;
    }
    std::cout << "Model: " << model << "\n";

    const auto tmp = fs::temp_directory_path() /
        ("intent-integration-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(tmp);

    try {
        // Tulis embedding config minimal
        const auto cfg_path = (tmp / "embedding.json").string();
        {
            std::ofstream f(cfg_path);
            f << "{ \"model\": { \"path\": \"" << model
              << "\", \"n_ctx\": 2048, \"n_batch\": 512 } }";
        }

        engine::Runtime runtime;
        runtime.configure_engine(engine::EngineConfig{});

        auto adapter = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
        require(adapter->initialize(cfg_path), "adapter initialize");
        require(adapter->dimension() > 0, "dimensi valid");
        std::cout << "Identity: " << adapter->identity_fingerprint() << "\n";

        auto defs = std::make_shared<intent::IntentDefinitionSet>(
            intent::parse_definitions(R"JSON({
              "intents": [
                { "key": "rag.user_query", "threshold": 0.3,
                  "examples": ["apa yang saya katakan","tampilkan pesan saya",
                               "saya tadi bilang apa","ulang perkataan saya"],
                  "state_enrichment": { "rag.role_filter": "user" } },
                { "key": "rag.assistant_response", "threshold": 0.3,
                  "examples": ["apa jawaban kamu","ulangi jawabanmu",
                               "kamu bilang apa tadi","apa yang kamu jawab"],
                  "state_enrichment": { "rag.role_filter": "assistant" } },
                { "key": "context_pressure",
                  "trigger": { "conditions": [
                    { "key": "context_usage_percent", "op": "gt", "value": 80 } ] },
                  "state_enrichment": { "hint.brevity": "true" } }
              ]
            })JSON"));

        intent::IntentRecognizer recognizer(adapter, defs);
        require(recognizer.build_prototypes(), "build prototypes");

        // [1] Klasifikasi teks nyata
        intent::IntentQuery q1;
        q1.text = "apa yang saya katakan tadi?";
        auto r1 = recognizer.process(q1);
        require(r1.ok() && !r1.matches.empty(), "hasil teks 1");
        std::cout << "[1] primary=" << r1.primary_intent
                  << " score=" << r1.confidence << "\n";
        require(r1.primary_intent == "rag.user_query", "intent user_query");
        require(r1.state.get_string("rag.role_filter") == "user", "enrichment user");

        intent::IntentQuery q2;
        q2.text = "ulangi jawabanmu tentang AI";
        auto r2 = recognizer.process(q2);
        std::cout << "[2] primary=" << r2.primary_intent
                  << " score=" << r2.confidence << "\n";
        require(r2.primary_intent == "rag.assistant_response", "intent assistant");

        // [3] Hybrid: teks + state pressure
        intent::IntentQuery q3 = q2;
        q3.state.set("context_usage_percent", 95.0f);
        auto r3 = recognizer.process(q3);
        require(r3.mode == "hybrid", "mode hybrid");
        require(r3.primary_intent == "rag.assistant_response", "teks tetap primary");
        require(r3.state_matches.size() == 1, "pressure fires");
        require(r3.state.get_bool("hint.brevity"), "enrichment state ikut");

        // [4] Persistensi prototype dengan fingerprint nyata
        const auto proto_path = (tmp / "proto.bin").string();
        require(recognizer.save_prototypes(proto_path), "save prototypes");

        auto adapter2 = std::make_shared<intent::RuntimeEmbeddingAdapter>(runtime);
        require(adapter2->initialize(cfg_path), "adapter2 init");
        intent::IntentRecognizer recognizer2(adapter2, defs);
        require(recognizer2.load_prototypes(proto_path), "load prototypes (fingerprint cocok)");
        auto r4 = recognizer2.process(q1);
        require(r4.primary_intent == "rag.user_query", "hasil konsisten setelah load");

        fs::remove_all(tmp);
        std::cout << "\n==> INTEGRATION TESTS LULUS\n";
        return 0;
    } catch (const std::exception& e) {
        std::error_code ec;
        fs::remove_all(tmp, ec);
        std::cerr << "\n[ERROR] " << e.what() << "\n";
        return 1;
    }
}
````

## File: tests/test_main.cpp
````cpp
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
````

## File: tests/test_multi_filter.cpp
````cpp
// Unit test untuk Multi-Filter Tahap 1 (SPOK/Klausa Bahasa Berspasi),
// Kalibrasi Centering, Negative Examples, dan Modulasi Saling Menguatkan/Melemahkan.
#include "intent-injector/intent_recognizer.hpp"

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
````

## File: tests/test_staged_triggers.cpp
````cpp
// Test filter bertahap: trigger berbasis aktivasi intent lain.
#include "intent-injector/intent_recognizer.hpp"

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
````

## File: CMakeLists.txt
````
# modules/intent-injector/CMakeLists.txt
cmake_minimum_required(VERSION 3.16)

set(INTENT_INJECTOR_STANDALONE OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(INTENT_INJECTOR_STANDALONE ON)
endif()

get_filename_component(INTENT_INJECTOR_ROOT_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../ ABSOLUTE)

# ---------------------------------------------------------------------------
# Mode STANDALONE: siapkan third-party & dependensi dari nol
# ---------------------------------------------------------------------------
if(INTENT_INJECTOR_STANDALONE)
    project(intent-injector LANGUAGES CXX C)
    enable_testing()
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    if(NOT TARGET llama)
        set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
        set(LLAMA_BUILD_COMMON   ON  CACHE BOOL "" FORCE)
        add_subdirectory(${INTENT_INJECTOR_ROOT_DIR}/third-party/llama.cpp
                         ${CMAKE_BINARY_DIR}/llama.cpp)
    endif()
endif()

# nlohmann_json harus ada SEBELUM runtime-engine (dia men-link target ini)
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_package(nlohmann_json QUIET)
    if(NOT nlohmann_json_FOUND)
        include(FetchContent)
        FetchContent_Declare(nlohmann_json
            URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
endif()

if(NOT TARGET runtime-engine)
    set(RUNTIME_ENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${INTENT_INJECTOR_ROOT_DIR}/modules/runtime-engine
                     ${CMAKE_BINARY_DIR}/runtime-engine)
endif()

# ---------------------------------------------------------------------------
# Library utama
# ---------------------------------------------------------------------------
file(GLOB_RECURSE INTENT_INJECTOR_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE INTENT_INJECTOR_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp)

if(NOT INTENT_INJECTOR_SOURCES)
    message(FATAL_ERROR "[intent-injector] Tidak ada .cpp di src/")
endif()

add_library(intent-injector STATIC
    ${INTENT_INJECTOR_SOURCES}
    ${INTENT_INJECTOR_HEADERS}
)
add_library(Simulacrum::IntentInjector ALIAS intent-injector)

target_include_directories(intent-injector
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# PUBLIC: header publik kami meng-include runtime-engine/runtime.hpp
target_link_libraries(intent-injector
    PUBLIC  runtime-engine
    PRIVATE nlohmann_json::nlohmann_json
)

target_compile_features(intent-injector PUBLIC cxx_std_17)
set_target_properties(intent-injector PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_compile_options(intent-injector PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wno-unused-parameter>
)

# ---------------------------------------------------------------------------
# Tests & demo
# ---------------------------------------------------------------------------
option(INTENT_INJECTOR_BUILD_TESTS    "Build intent-injector tests"    ON)
option(INTENT_INJECTOR_BUILD_EXAMPLES "Build intent-injector demo"     ON)

if(INTENT_INJECTOR_BUILD_TESTS)
    add_executable(intent-injector-tests tests/test_main.cpp)
    target_link_libraries(intent-injector-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_tests COMMAND intent-injector-tests)

    add_executable(intent-injector-integration-tests tests/test_integration.cpp)
    target_link_libraries(intent-injector-integration-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_integration_tests COMMAND intent-injector-integration-tests)

    add_executable(intent-injector-staged-tests tests/test_staged_triggers.cpp)
    target_link_libraries(intent-injector-staged-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_staged_tests COMMAND intent-injector-staged-tests)

    add_executable(intent-injector-multi-filter-tests tests/test_multi_filter.cpp)
    target_link_libraries(intent-injector-multi-filter-tests PRIVATE intent-injector)
    add_test(NAME intent_injector_multi_filter_tests COMMAND intent-injector-multi-filter-tests)
endif()

if(INTENT_INJECTOR_BUILD_EXAMPLES)
    add_executable(intent-injector-demo examples/demo.cpp)
    target_link_libraries(intent-injector-demo PRIVATE intent-injector)
endif()

message(STATUS "[intent-injector] Target configured (standalone=${INTENT_INJECTOR_STANDALONE})")
````
