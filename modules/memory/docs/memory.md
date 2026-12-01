# Panduan Lengkap Penggunaan `memory` untuk Developer

Dokumen ini ditujukan bagi developer yang ingin mengintegrasikan modul `memory` sebagai dependency di aplikasi mereka. Dokumen mencakup setup CMake, konsep arsitektur LAM v2, seluruh API publik, pola penggunaan umum, hingga best practices dan troubleshooting.

---

## Daftar Isi

1. [Setup & Integrasi CMake](#1-setup--integrasi-cmake)
2. [Arsitektur & Konsep Kunci LAM v2](#2-arsitektur--konsep-kunci-lam-v2)
3. [Konfigurasi JSON (`memory.json`)](#3-konfigurasi-json-memoryjson)
4. [Sistem Template JSON Hierarkis](#4-sistem-template-json-hierarkis)
5. [Lifecycle & Thread Safety](#5-lifecycle--thread-safety)
6. [API CRUD Dasar](#6-api-crud-dasar)
7. [API Pencarian (Normal & Anchor-Scoped)](#7-api-pencarian-normal--anchor-scoped)
8. [API Graf Asosiasi (H-CSR)](#8-api-graf-asosiasi-h-csr)
9. [Keamanan Fingerprint & Rebuild](#9-keamanan-fingerprint--rebuild)
10. [Error Handling & Status Codes](#10-error-handling--status-codes)
11. [Pola Umum & Best Practices](#11-pola-umum--best-practices)
12. [Troubleshooting](#12-troubleshooting)

---

## 1. Setup & Integrasi CMake

### 1.1 Menambahkan sebagai Dependency

`memory` diekspor sebagai target CMake `LlamaSeed::Memory` (alias dari library `memory`). Ada dua cara integrasi:

**Opsi A — Submodule di proyek monorepo (disarankan):**

```cmake
# Di CMakeLists.txt root proyek Anda
add_subdirectory(modules/memory)
```

**Opsi B — Standalone build:**

```bash
cd modules/memory
cmake -S . -B build
cmake --build build -j
```

### 1.2 Menghubungkan ke Target Aplikasi Anda

```cmake
add_executable(my_app src/main.cpp)

target_link_libraries(my_app PRIVATE
    LlamaSeed::Memory              # memory module
    LlamaSeed::Engine              # runtime-engine (untuk adapter embedding)
    LlamaSeed::RagStore            # rag-store (untuk search_index)
    nlohmann_json::nlohmann_json   # untuk payload JSON
    SQLite::SQLite3                # transitive, tapi eksplisit lebih aman
)

target_compile_features(my_app PRIVATE cxx_std_17)
```

### 1.3 Header yang Perlu Di-include

Hanya header di `include/memory/` yang merupakan **API publik stabil**.

```cpp
// Facade utama & tipe data
#include "memory/memory_store.hpp"
#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"

// Adapter embedding
#include "memory/embedding_adapter.hpp"
#include "memory/runtime_embedding_adapter.hpp"

// Template registry (untuk custom template)
#include "memory/template_registry.hpp"

// Fingerprint guard (untuk audit keamanan)
#include "memory/fingerprint_guard.hpp"
```

### 1.4 Dependensi

`memory` bergantung pada:
- **`runtime-engine`** (`LlamaSeed::Engine`) — untuk `RuntimeEmbeddingAdapter`
- **`rag-store`** (`LlamaSeed::RagStore`) — untuk `SearchIndexManager`
- **`nlohmann_json`** — untuk payload JSON
- **SQLite3** — untuk DB utama, shards, dan graf H-CSR
- **C++17** standar

---

## 2. Arsitektur & Konsep Kunci LAM v2

### 2.1 Namespace

```cpp
namespace simulacrum::memory {
    class MemoryStore;              // Facade utama
    class TemplateRegistry;         // Sistem template JSON hierarkis
    class MemoryEmbeddingAdapter;   // Antarmuka abstrak embedding
    class RuntimeEmbeddingAdapter;  // Adapter nyata (pinjam Runtime)
    class FingerprintGuard;         // Pengelola keamanan fingerprint
    struct MemoryConfig;            // Konfigurasi penyimpanan
    struct MemoryRecord;            // Record penuh (3 zona)
    struct MemoryLocation;          // Indeks lokasi O(1)
    struct MemoryLink;              // Edge graf
    struct MemorySearchQuery;       // Query pencarian
    struct MemorySearchResult;      // Hasil pencarian
    struct GraphQuery;              // Query traversal graf
    struct GraphTraverseResult;     // Hasil traversal
    enum class MemoryLayer;         // Surface / Deep
    enum class EpistemicLevel;      // UserFact / Observation / Hypothesis
    enum class RelationType;        // Supersedes / Contradicts / RelatedTo / ...
    enum class MemoryStatus;        // Kode status error
}
```

### 2.2 Diagram Arsitektur

```text
┌──────────────────────────────────────────────────────────────────────┐
│                    MemoryStore (Facade / PIMPL)                      │
│   • add / overwrite / supersede / archive / remove                   │
│   • get / locate / search / search_by_anchor                         │
│   • link / unlink / traverse / get_supersede_chain / get_conflicts   │
└──────────────────────────────────────────────────────────────────────┘
         │                 │                    │                 │
         ▼                 ▼                    ▼                 ▼
┌─────────────────┐ ┌────────────────┐ ┌────────────────┐ ┌──────────────────┐
│ TemplateRegistry│ │ MainCoordinator│ │ ShardStoreMgr  │ │ SearchIndexMgr   │
│ (JSON hierarki) │ │ DB             │ │ (shards/*.sql) │ │ (search_index/)  │
│                 │ │ memory_main.   │ │                │ │ via RagStoreMgr  │
│ • atomic.*      │ │ sqlite         │ │ • decision.sql │ │ • decision_search│
│ • episode       │ │                │ │ • fact.sql     │ │ • fact_search    │
│                 │ │ • memory_meta  │ │ • episode.sql  │ │ • preference_... │
│                 │ │ • memory_loc.  │ │                │ │                  │
└─────────────────┘ └────────┬───────┘ └────────────────┘ └──────────────────┘
                             │
                             ▼
                    ┌────────────────┐
                    │ HcsrGraphIndex │
                    │ (2-Level CSR)  │
                    │ graph_csr_dir  │
                    │ graph_csr_chunk│
                    └────────────────┘
                             │
                             ▼
                    ┌────────────────────────────────┐
                    │ FingerprintGuard               │
                    │ embedding_fingerprint.json     │
                    │ (keamanan level folder)        │
                    └────────────────────────────────┘
```

### 2.3 Empat Sumbu Model Memori LAM v2

| Sumbu | Pembagian | Peran |
|-------|-----------|-------|
| **1. Lapisan** | `Surface` (Atomic) / `Deep` (Episode) | Surface dipindai Proaktif Dangkal; Deep hanya dibuka lewat asosiasi |
| **2. Ruang Lingkup** | `Global` / `Domain → Topik` | Isolasi antar-subjek, Episode lintas waktu |
| **3. Jenis (`kind`)** | `preference`, `fact`, `decision`, `state`, `procedure`, `doc_anchor` | Menentukan prioritas & arah asosiasi |
| **4. Epistemik** | `user_fact` > `observation` > `hypothesis` | Hierarki kebenaran + tanda konflik |

### 2.4 Record Format 3 Zona

Setiap `MemoryRecord` terdiri dari 3 zona yang terpisah tegas:

```json
{
  "system": {
    "memory_id": "M-000104",
    "node_id": 42,
    "template_id": "atomic.decision",
    "storage_group": "decision",
    "layer": "surface",
    "lifecycle_status": "active",
    "supersede_depth": 0,
    "has_conflict": false,
    "epistemic": "user_fact",
    "created_at": 1700000000000,
    "updated_at": 1700000000000,
    "last_reinforced_at": 1700000000000
  },
  "metadata": {
    "scope": "topic",
    "domain": "Proyek",
    "topic_id": "T-0001",
    "entities": ["LAM v2", "H-CSR"],
    "origin_episode_id": "E-000042"
  },
  "llm_content": {
    "kind_label": "Keputusan",
    "topic_label": "Proyek/LAM",
    "text": "LAM v2 memakai satu konteks 8192 token."
  }
}
```

**PENTING:**
- Zona `system` **100% dikelola engine** — caller tidak boleh mengisinya.
- Zona `metadata` berisi data terstruktur (topic_id, entities, scope, dll).
- Zona `llm_content` berisi teks yang akan ditampilkan ke LLM.

### 2.5 Struktur Folder Penyimpanan

```text
<storage_dir>/
├── memory_main.sqlite              # DB utama (locator + graf H-CSR)
├── embedding_fingerprint.json      # Manifest keamanan embedding
├── shards/
│   ├── decision.sqlite             # Atomic decision
│   ├── fact.sqlite                 # Atomic fact
│   ├── preference.sqlite           # Atomic preference
│   ├── state.sqlite                # Atomic state
│   ├── procedure.sqlite            # Atomic procedure
│   ├── doc_anchor.sqlite           # Atomic doc_anchor
│   └── episode.sqlite              # Episode (Deep layer)
├── search_index/
│   ├── decision_search.sqlite      # RagStore untuk decision
│   ├── fact_search.sqlite          # RagStore untuk fact
│   └── ...                         # (hanya grup searchable)
└── turn_stream.sqlite              # (dikelola agent-app, bukan memory)
```

---

## 3. Konfigurasi JSON (`memory.json`)

### 3.1 Contoh Lengkap

```json
{
  "memory": {
    "storage_dir": "data/lam/memory",
    "template_paths": [],
    "fingerprint_policy": "reject",
    "search_index": {
      "vector_precision": "float16",
      "distance_metric": "cosine",
      "total_ram_bytes": 41943040,
      "per_group_ram_bytes": 16777216,
      "flush_threshold_ops": 32,
      "flush_threshold_bytes": 1048576,
      "auto_flush_on_close": true
    },
    "sqlite": {
      "cache_kb": 1024,
      "busy_timeout_ms": 3000,
      "journal_mode": "truncate"
    },
    "graph_csr": {
      "partition_nodes": 128,
      "max_chunk_edges": 256,
      "merge_threshold_edges": 96,
      "chunk_cache_capacity": 128
    },
    "lifecycle": {
      "supersede_archive_depth": 3,
      "enforce_epistemic_guard": true,
      "auto_archive_orphan_episodes": true
    }
  }
}
```

### 3.2 Field Penting

| Field | Nilai | Keterangan |
|-------|-------|------------|
| `storage_dir` | absolute path | Folder utama penyimpanan. Dibuat otomatis jika belum ada |
| `template_paths` | array string | Kosong = pakai built-in LAM v2. Bisa diisi path file/folder JSON custom |
| `fingerprint_policy` | `reject` / `auto_rebuild` / `read_only_no_search` | Kebijakan saat model embedding berubah |
| `search_index.vector_precision` | `float32` / `float16` / `int8` | Presisi vektor di RagStore |
| `search_index.distance_metric` | `cosine` / `dot` / `euclidean` | Metrik jarak |
| `search_index.total_ram_bytes` | byte | Anggaran RAM global untuk seluruh search shard |
| `search_index.per_group_ram_bytes` | byte | Anggaran RAM per storage_group |
| `graph_csr.partition_nodes` | integer | Jumlah node per partisi Level 1 H-CSR |
| `graph_csr.max_chunk_edges` | integer | Batas edge per chunk Level 2 (auto-split bila melebihi) |
| `lifecycle.supersede_archive_depth` | integer | Depth > N otomatis menjadi `archived` |
| `lifecycle.enforce_epistemic_guard` | boolean | `hypothesis` dilarang supersede `user_fact` |
| `lifecycle.auto_archive_orphan_episodes` | boolean | Episode yatim otomatis `archived_cold` |

### 3.3 Kebijakan Fingerprint

| Policy | Perilaku |
|--------|----------|
| `reject` | Gagal cepat saat `open()` bila fingerprint berubah |
| `auto_rebuild` | Hapus `search_index/` lama, re-embed seluruh memori aktif |
| `read_only_no_search` | DB utama & graf bisa dibaca, search/write dikunci |

---

## 4. Sistem Template JSON Hierarkis

### 4.1 Template Bawaan LAM v2

Jika `template_paths` kosong, `MemoryStore` otomatis memuat template bawaan:

| Template ID | Lapisan | Storage Group | Epistemik Default | Searchable |
|-------------|---------|---------------|-------------------|------------|
| `memory.root` | surface | general | observation | ya (abstract) |
| `atomic` | surface | general | observation | ya (abstract) |
| `atomic.decision` | surface | decision | user_fact | ya |
| `atomic.preference` | surface | preference | user_fact | ya |
| `atomic.fact` | surface | fact | user_fact | ya |
| `atomic.state` | surface | state | observation | ya |
| `atomic.procedure` | surface | procedure | observation | ya |
| `atomic.doc_anchor` | surface | doc_anchor | observation | ya |
| `episode` | deep | episode | none (non-epistemic) | **tidak** |

### 4.2 Contoh Template Custom

Anda bisa memperluas hierarki dengan template JSON sendiri:

```json
{
  "version": 1,
  "templates": {
    "atomic.code_decision": {
      "extends": "atomic.decision",
      "memory_system": {
        "search_index_fields": ["+metadata.repo"]
      },
      "fields": {
        "metadata": {
          "domain": { "default": "Teknis" },
          "repo": { "type": "string", "default": "llama-seed", "required": true }
        }
      }
    }
  }
}
```

**Aturan Pewarisan:**
- `extends` wajib merujuk template yang sudah didefinisikan
- Child **tidak boleh** mengubah `type` field dari parent
- `search_index_fields` dengan prefix `+` bersifat inkremental (menambah, bukan menimpa)
- Siklus pewarisan langsung ditolak saat `compile()`

### 4.3 Proteksi Zona `system`

Input caller **dilarang** menyertakan blok `system`:

```cpp
// DITOLAK dengan ErrorValidationFailed
auto r = store.add("atomic.decision", {
    {"system", {{"memory_id", "FAKE"}}},   // ← BLOK INI DILARANG
    {"metadata", {{"topic_id", "T-0001"}}},
    {"llm_content", {{"text", "Halo"}}}
});
```

---

## 5. Lifecycle & Thread Safety

### 5.1 Pola Inisialisasi Standar

```cpp
#include "memory/memory_store.hpp"
#include "memory/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum::memory;

int main() {
    // 1. Siapkan Runtime (satu instance untuk seluruh aplikasi)
    engine::Runtime runtime;
    runtime.configure_engine(engine::EngineConfig{});

    // 2. Buat adapter embedding (meminjam Runtime, non-owning)
    auto embedder = std::make_shared<RuntimeEmbeddingAdapter>(runtime);
    if (!embedder->initialize("config/embedding.json")) {
        std::cerr << "Gagal initialize embedding adapter\n";
        return 1;
    }

    // 3. Muat konfigurasi memory
    MemoryConfig cfg;
    try {
        cfg = load_memory_config("config/memory.json");
    } catch (const std::exception& e) {
        std::cerr << "Gagal muat memory.json: " << e.what() << "\n";
        return 1;
    }

    // 4. Buka MemoryStore
    MemoryStore store;
    auto r = store.open(cfg, embedder);
    if (!r.ok()) {
        std::cerr << "Gagal buka store: " << memory_status_name(r.status)
                  << " - " << r.error_message << "\n";
        return 1;
    }

    // 5. Gunakan store...
    // ...

    // 6. Shutdown eksplisit (opsional, destructor juga memanggil close)
    store.flush();
    store.close();
    return 0;
}
```

### 5.2 Thread Safety

- **`MemoryStore`** memakai `std::shared_mutex`:
  - Operasi **baca** (`get`, `locate`, `search`, `traverse`, `stats`, `is_open`) → **paralel** antar-thread.
  - Operasi **tulis** dan **lifecycle** (`open`, `close`, `flush`, `add`, `overwrite`, `supersede`, `archive`, `remove`, `link`, `unlink`) → **eksklusif**.
- **`RuntimeEmbeddingAdapter`** memakai `shared_mutex` internal — `initialize()` eksklusif, `embed()`/`embed_batch()` boleh paralel.
- Satu instance `MemoryStore` **boleh** dipakai dari banyak thread secara bersamaan.

### 5.3 Shutdown Aman

```cpp
store.flush();   // Pastikan seluruh dirty buffer di search_index ter-flush
store.close();   // Idempotent, aman dipanggil berkali-kali
```

---

## 6. API CRUD Dasar

### 6.1 Menambah Atomic Memory (ADD)

```cpp
// Atomic Decision (surface, searchable, user_fact default)
auto r = store.add("atomic.decision", {
    {"metadata", {
        {"topic_id", "T-0001"},
        {"domain", "Proyek"},
        {"entities", {"LAM v2", "H-CSR"}},
        {"origin_episode_id", "E-000042"}   // auto-link ke Episode via H-CSR!
    }},
    {"llm_content", {
        {"topic_label", "Proyek/LAM"},
        {"text", "LAM v2 memakai konteks 8192 dengan soft budget 4096."}
    }}
});

if (!r.ok()) {
    std::cerr << "Add gagal: " << r.error_message << "\n";
    return;
}

const auto& rec = r.value;
std::cout << "ID baru: " << rec.system.memory_id << "\n";        // mis. "M-000001"
std::cout << "Node ID: " << rec.system.node_id << "\n";          // padat untuk H-CSR
std::cout << "Epistemic: " << epistemic_name(rec.system.epistemic) << "\n";  // "user_fact"
```

### 6.2 Menambah Episode (Deep Layer, Non-Searchable)

```cpp
auto ep = store.add("episode", {
    {"metadata", {
        {"topic_id", "T-0001"},
        {"source_turns", {{"from_turn", 1}, {"to_turn", 12}}}
    }},
    {"llm_content", {
        {"topic_label", "Proyek/LAM"},
        {"time_label",  "2026-11-16"},
        {"title",       "Penetapan Desain LAM v2"},
        {"summary",     "Pindah ke satu konteks dan graf H-CSR."},
        {"events",      {"Tetapkan satu konteks", "Tetapkan H-CSR"}}
    }}
});

// ep.value.system.memory_id → "E-000001"
// ep.value.system.layer → MemoryLayer::Deep
// ep.value.system.epistemic → EpistemicLevel::None (episode non-epistemik)
```

### 6.3 Menambah dengan Embedding Precomputed

Jika Anda sudah menghitung embedding di luar (mis. dari batch), lewati komputasi ulang:

```cpp
std::vector<float> vec = ...;  // dari Runtime::embed() atau cache
auto r = store.add("atomic.fact", payload, vec);
```

### 6.4 Menimpa In-Place (`overwrite`)

```cpp
// Menimpa M-000001 dengan data baru (bisa pindah template/shard!)
auto ov = store.overwrite("M-000001", {
    {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
    {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Fakta final."}}}
}, "atomic.fact");  // ← pindah dari decision ke fact shard

// ov.value.system.storage_group == "fact"
```

### 6.5 Menimpa Berantai (`supersede`) — Khas LAM v2

```cpp
auto s = store.supersede("M-000001", {
    {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
    {"llm_content", {{"topic_label", "Proyek/LAM"},
                     {"text", "LAM v2 revisi: konteks 8192."}}}
});

if (!s.ok()) {
    std::cerr << "Supersede gagal: " << s.error_message << "\n";
    return;
}

// s.value.new_record         → record baru (depth=0)
// s.value.superseded_record  → record lama (depth=1, status="superseded")
// s.value.created_edge       → edge Supersedes di H-CSR
// s.value.auto_archived_ids  → record yang otomatis jadi "archived" (depth > N)
// s.value.archived_episode_ids → Episode yatim yang otomatis "archived_cold"
```

**Proteksi Epistemik:**
```cpp
// hypothesis TIDAK BOLEH supersede user_fact → ditolak otomatis!
auto bad = store.supersede("M-000001", {
    {"epistemic", "hypothesis"},   // ← akan ditolak
    {"metadata", ...},
    {"llm_content", ...}
});
// bad.status == MemoryStatus::ErrorEpistemicViolation
```

### 6.6 Menghapus (Soft & Hard)

```cpp
// Soft delete → archived (surface) atau archived_cold (deep)
auto a = store.archive("M-000001");
// a.value.new_status == "archived"
// a.value.archived_episode_ids → Episode yatim yang ikut diarsipkan

// Hard delete → hapus permanen dari shard, locator, search_index, & graf H-CSR
auto d = store.remove("M-000001");
// d.value.new_status == "deleted"
// d.value.removed_edges_count → jumlah edge H-CSR yang terhapus
```

### 6.7 Membaca Record

```cpp
auto g = store.get("M-000001");
if (!g.ok()) {
    std::cerr << "Get gagal: " << g.error_message << "\n";
    return;
}

const auto& rec = g.value;
std::cout << "ID: " << rec.system.memory_id << "\n";
std::cout << "Template: " << rec.system.template_id << "\n";
std::cout << "Status: " << rec.system.lifecycle_status << "\n";
std::cout << "Text: " << rec.llm_content["text"].get<std::string>() << "\n";

// JSON output lengkap (3 zona)
std::cout << rec.to_json().dump(2) << "\n";
```

### 6.8 LokasI O(1)

```cpp
auto loc = store.locate("M-000001");
if (loc.ok()) {
    std::cout << "Shard: " << loc.value.storage_group << "\n";
    std::cout << "Node ID: " << loc.value.node_id << "\n";
    std::cout << "Searchable: " << (loc.value.searchable ? "ya" : "tidak") << "\n";
}
```

---

## 7. API Pencarian (Normal & Anchor-Scoped)

### 7.1 Pencarian Semantik Normal

```cpp
MemorySearchQuery q;
q.top_k = 8;
q.min_score = 0.4f;
// q.storage_groups = {"decision", "fact"};  // kosong = semua grup searchable
// q.template_ids = {"atomic.decision"};     // kosong = semua template
// q.filters = ...;                          // MetadataCondition

auto r = store.search("konteks 8192 LAM", q);
if (!r.ok()) {
    std::cerr << "Search gagal: " << r.error_message << "\n";
    return;
}

std::cout << "Scanned: " << r.value.total_scanned
          << " hits: " << r.value.hits.size()
          << " elapsed: " << r.value.elapsed_ms << " ms\n";

for (const auto& hit : r.value.hits) {
    std::cout << "  [" << hit.score << "] " << hit.record.system.memory_id
              << " (" << hit.storage_group << ")\n";
    std::cout << "    " << store.render_record(hit.record) << "\n";
}
```

### 7.2 Pencarian dengan Filter Metadata

```cpp
MemorySearchQuery q;
q.top_k = 5;
q.filters.push_back({
    "metadata.scope",
    MetadataCondition::Op::Equals,
    {"topic"}
});
q.filters.push_back({
    "metadata.topic_id",
    MetadataCondition::Op::In,
    {"T-0001", "T-0002"}
});

auto r = store.search("keputusan proyek", q);
```

### 7.3 Anchor-Scoped Search (Khas LAM v2)

Pencarian terbatas pada memori yang **terasosiasi** dengan anchor tertentu via graf H-CSR:

```cpp
MemorySearchQuery q;
q.top_k = 5;
q.anchor_scope.anchor_ids = {"M-000104"};          // anchor utama
q.anchor_scope.relations = {RelationType::RelatedTo, RelationType::DependsOn};
q.anchor_scope.direction = TraverseDirection::Both;
q.anchor_scope.max_hops = 2;
q.anchor_scope.max_candidates = 64;
q.anchor_scope.include_anchors = false;
q.anchor_scope.allow_non_active = false;
q.anchor_scope.fallback_embed_unindexed = true;    // embed on-the-fly untuk Episode

auto r = store.search("rag-store mlock SQLite", q);

// r.value.anchor_scope_applied == true
// r.value.anchor_ids == {"M-000104"}
for (const auto& hit : r.value.hits) {
    if (hit.anchor_trace.has_value()) {
        const auto& t = hit.anchor_trace.value();
        std::cout << "  via " << relation_name(t.via_relation)
                  << " dari " << t.from_memory_id
                  << " (hop " << t.hop_depth << ")\n";
    }
}
```

### 7.4 Pencarian Murni Anchor (Tanpa Query Teks/Vektor)

```cpp
MemorySearchQuery q;
q.top_k = 10;
q.anchor_scope.anchor_ids = {"M-000104"};
q.anchor_scope.relations = {RelationType::Contradicts};

auto r = store.search_by_anchor(q);
// Hanya mengembalikan lawan konflik, tanpa ranking semantik
```

### 7.5 Pencarian dengan Vektor Precomputed

```cpp
std::vector<float> vec = ...;  // dari Runtime::embed()
auto r = store.search(vec, q);
```

---

## 8. API Graf Asosiasi (H-CSR)

### 8.1 Menautkan Dua Memori

```cpp
auto link = store.link(
    "M-000001",                              // source
    "M-000002",                              // target
    RelationType::Contradicts,               // jenis relasi
    "E-000042"                               // origin_episode_id (opsional)
);

if (link.ok()) {
    std::cout << "Edge dibuat: " << link.value.source_id
              << " --" << relation_name(link.value.relation) << "--> "
              << link.value.target_id << "\n";
}

// has_conflict otomatis aktif di KEDUA sisi untuk RelationType::Contradicts!
```

### 8.2 Jenis Relasi (`RelationType`)

| Relasi | Keterangan |
|--------|------------|
| `Supersedes` | Record baru menggantikan record lama (otomatis saat `supersede()`) |
| `Contradicts` | Pertentangan fakta (memicu flag `has_conflict`) |
| `RelatedTo` | Asosiasi umum |
| `DependsOn` | Ketergantungan |
| `Supports` | Dukungan |
| `OriginEpisode` | Atomic → Episode asal (otomatis saat `origin_episode_id` diisi) |
| `SupportedByEpisode` | Atomic → Episode pendukung (otomatis saat `supporting_episode_ids` diisi) |
| `PrevEpisode` | Episode → Episode sebelumnya (otomatis saat `prev_episode_id` diisi) |

### 8.3 Melepaskan Tautan

```cpp
auto u = store.unlink("M-000001", "M-000002", RelationType::Contradicts);
// u.value == true jika edge berhasil dihapus
// has_conflict otomatis diperbarui di kedua sisi
```

### 8.4 Traversal Graf (BFS Terkontrol)

```cpp
GraphQuery q;
q.relations = {RelationType::RelatedTo, RelationType::DependsOn};
q.direction = TraverseDirection::Both;
q.max_depth = 2;
q.max_nodes = 32;
q.include_start = false;
q.include_archived = false;

auto tr = store.traverse({"M-000104"}, q);
if (!tr.ok()) {
    std::cerr << "Traverse gagal: " << tr.error_message << "\n";
    return;
}

std::cout << "Nodes ditemukan: " << tr.value.nodes.size() << "\n";
for (const auto& n : tr.value.nodes) {
    std::cout << "  depth=" << n.depth
              << " via=" << relation_name(n.via_relation)
              << " dari=" << n.from_memory_id
              << " → " << n.record.system.memory_id << "\n";
}

std::cout << "Edges: " << tr.value.edges.size() << "\n";
```

### 8.5 Rantai Supersede & Lawan Konflik

```cpp
// Rantai supersede (riwayat perubahan)
auto chain = store.get_supersede_chain("M-000104", /*max_depth=*/5);
// chain.value.nodes berisi record lama terurut depth ASC

// Lawan konflik (!KONFLIK)
auto conflicts = store.get_conflicts("M-000104");
// conflicts.value.nodes berisi memori yang bertentangan
```

---

## 9. Keamanan Fingerprint & Rebuild

### 9.1 Konsep

`FingerprintGuard` memastikan vektor embedding dari model/preprocessing berbeda **tidak pernah tercampur** di indeks yang sama. Manifest disimpan di `<storage_dir>/embedding_fingerprint.json`.

### 9.2 Verifikasi Otomatis saat `open()`

```cpp
MemoryConfig cfg;
cfg.storage_dir = "data/lam/memory";
cfg.fingerprint_policy = FingerprintMismatchPolicy::Reject;

auto r = store.open(cfg, embedder);
// Jika model embedding berubah (dimensi, pooling, model_id, dll):
//   Reject           → r.status == ErrorEmbeddingMismatch
//   AutoRebuild      → search_index/ dihapus & dibangun ulang otomatis
//   ReadOnlyNoSearch → store terbuka dalam mode read-only
```

### 9.3 Rebuild Manual

```cpp
auto r = store.rebuild_search_index();
if (!r.ok()) {
    std::cerr << "Rebuild gagal: " << r.error_message << "\n";
}
```

**Alur 2-Fase Aman Crash:**
1. `begin_rebuild()` → tulis manifest dengan `status="rebuilding"`
2. Hapus file `search_index/` lama, re-embed seluruh memori aktif
3. `finish_rebuild()` → tulis manifest dengan `status="ready"`

Jika crash di tengah, `open()` berikutnya akan mendeteksi `InterruptedRebuild` dan melakukan rebuild ulang.

### 9.4 Inspeksi Manual

```cpp
FingerprintGuard guard(cfg.storage_dir);
auto expected = FingerprintGuard::build_expected(
    embedder->identity(), cfg, store.templates().searchable_storage_groups());

auto chk = guard.verify(expected);
switch (chk.state) {
    case FingerprintCheckState::FreshDirectory:      // folder baru
    case FingerprintCheckState::Matched:             // cocok 100%
    case FingerprintCheckState::Mismatch:            // ada perbedaan
    case FingerprintCheckState::InterruptedRebuild:  // rebuild terputus
    case FingerprintCheckState::MissingOrCorrupted:  // file hilang/korup
}
```

---

## 10. Error Handling & Status Codes

### 10.1 Memeriksa Hasil

```cpp
auto r = store.add("atomic.decision", payload);
if (!r.ok()) {
    std::cerr << "Status: " << memory_status_name(r.status) << "\n";
    std::cerr << "Pesan : " << r.error_message << "\n";
    return;
}
```

### 10.2 Daftar Status Code

| Status | Keterangan |
|--------|------------|
| `Success` | Operasi berhasil |
| `ErrorInvalidConfig` | Konfigurasi/request tidak valid |
| `ErrorNotOpen` | Store belum dibuka atau sudah ditutup |
| `ErrorAlreadyExists` | Record dengan ID sama sudah ada |
| `ErrorNotFound` | Record tidak ditemukan |
| `ErrorTemplateNotFound` | Template ID tidak dikenal |
| `ErrorTemplateAbstract` | Template abstract tidak bisa diinstansiasi |
| `ErrorTemplateInvalid` | Definisi template JSON tidak valid |
| `ErrorValidationFailed` | Payload input gagal validasi (termasuk injeksi zona `system`) |
| `ErrorEpistemicViolation` | `hypothesis` mencoba supersede `user_fact` |
| `ErrorEmbeddingNotReady` | Adapter embedding belum siap |
| `ErrorEmbeddingFailed` | Embedding gagal dihitung |
| `ErrorEmbeddingMismatch` | Dimensi/identitas embedding tidak cocok |
| `ErrorIndexCorrupted` | Indeks pencarian korup |
| `ErrorReadOnly` | Store dalam mode read-only |
| `ErrorGraphInvalid` | Edge graf tidak valid (mis. self-loop) |
| `ErrorStorageIo` | Error I/O SQLite / filesystem |
| `ErrorInternal` | Error internal tak terduga |

### 10.3 Pola Error Umum

**1. Template abstract:**
```cpp
auto r = store.add("atomic", payload);
// r.status == ErrorTemplateAbstract
```

**2. Field wajib hilang:**
```cpp
auto r = store.add("atomic.decision", {
    {"llm_content", {{"text", "Halo"}}}
    // metadata.topic_id hilang → ErrorValidationFailed
});
```

**3. Injeksi zona system:**
```cpp
auto r = store.add("atomic.decision", {
    {"system", {{"memory_id", "FAKE"}}},  // ← DITOLAK
    {"metadata", ...},
    {"llm_content", ...}
});
// r.status == ErrorValidationFailed
```

**4. Dimensi embedding tidak cocok:**
```cpp
std::vector<float> wrong_dim(128, 0.0f);  // model 768-dim
auto r = store.add("atomic.fact", payload, wrong_dim);
// r.status == ErrorValidationFailed
```

---

## 11. Pola Umum & Best Practices

### 11.1 Integrasi dengan `runtime-engine` (RAG Pipeline)

```cpp
#include "memory/memory_store.hpp"
#include "memory/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum::memory;

// 1. Embed query
auto emb = runtime.embed("config/embedding.json", user_query);
if (!emb.ok()) { /* handle error */ }

// 2. Search dengan embedding + filter metadata
MemorySearchQuery q;
q.top_k = 5;
q.filters.push_back({"metadata.scope", MetadataCondition::Op::Equals, {"topic"}});

auto sr = store.search(emb.value.values, q);

// 3. Validasi identitas embedding (jangan campur vektor beda model!)
for (const auto& hit : sr.value.hits) {
    // hit.record sudah berisi data lengkap 3 zona
    std::cout << store.render_record(hit.record) << "\n";
}
```

### 11.2 Konsolidasi LAM v2 (Compare-then-Decide)

```cpp
// 1. Cari kandidat Atomic aktif lama yang relevan
MemorySearchQuery cq;
cq.top_k = 10;
auto candidates = store.search("judul episode", cq);

// 2. LLM memutuskan aksi: ADD / REINFORCE / SUPERSEDE / CONTRADICT / NONE

// 3a. ADD → tambah record baru
auto new_rec = store.add("atomic.decision", payload);

// 3b. REINFORCE → overwrite in-place (bisa promote epistemic)
auto old = store.get("M-000001");
auto meta = old.value.metadata;
meta["supporting_episode_ids"].push_back("E-000042");
auto upd = store.overwrite("M-000001", {
    {"epistemic", "user_fact"},   // promote dari hypothesis
    {"metadata", meta},
    {"llm_content", old.value.llm_content}
});

// 3c. SUPERSEDE → timpa berantai (otomatis depth+1, auto-archive > N)
auto sup = store.supersede("M-000001", new_payload);

// 3d. CONTRADICT → tambah record baru + link Contradicts
auto contra = store.add("atomic.state", payload);
store.link(contra.value.system.memory_id, "M-000001", RelationType::Contradicts, "E-000042");
```

### 11.3 Anchor-Scoped RAG (Asosiasi Terarah)

```cpp
// User bertanya tentang keputusan LAM → tarik hanya memori terasosiasi
MemorySearchQuery q;
q.top_k = 5;
q.anchor_scope.anchor_ids = {anchor_decision_id};
q.anchor_scope.relations = {
    RelationType::RelatedTo,
    RelationType::DependsOn,
    RelationType::SupportedByEpisode
};
q.anchor_scope.max_hops = 2;
q.anchor_scope.fallback_embed_unindexed = true;  // Episode ikut di-rank

auto r = store.search(user_query, q);
// Hanya memori dalam sub-graf asosiasi anchor yang muncul
```

### 11.4 Render Record untuk LLM

```cpp
// Render 1 record ke format teks LLM (menggunakan blok "render" template)
std::string line = store.render_record(rec);
// Contoh output:
// - [Keputusan | Proyek/LAM | Fakta User] LAM v2 memakai konteks 8192.

// Render banyak record dengan separator
std::string block = store.render_records(records, "\n");
```

### 11.5 Custom Template

```cpp
// Muat template custom dari file
TemplateRegistry reg;
reg.add_definitions_from_file("templates/custom.json");
reg.compile();

// Atau pakai custom template saat buka store
MemoryConfig cfg;
cfg.storage_dir = "data/lam/memory";
cfg.template_paths = {"templates/custom.json"};
store.open(cfg, embedder);

// Gunakan template custom
auto r = store.add("atomic.code_decision", {
    {"metadata", {{"topic_id", "T-0009"}, {"repo", "llama-seed"}}},
    {"llm_content", {{"text", "Pakai H-CSR chunk max 256."}}}
});
```

### 11.6 Mode Read-Only Pasca Fingerprint Mismatch

```cpp
MemoryConfig cfg;
cfg.storage_dir = "data/lam/memory";
cfg.fingerprint_policy = FingerprintMismatchPolicy::ReadOnlyNoSearch;

auto r = store.open(cfg, embedder_v2);  // embedder_v2 beda model
if (r.ok() && store.is_read_only()) {
    // Bisa baca data lama, tapi tidak bisa search/write
    auto rec = store.get("M-000001");   // OK
    auto sr = store.search("query", q); // ErrorReadOnly
    auto add = store.add("atomic.fact", payload);  // ErrorReadOnly
}
```

---

## 12. Troubleshooting

### 12.1 `ErrorEmbeddingMismatch` saat `open()`

**Gejala:** Store gagal dibuka setelah ganti model embedding.

**Penyebab:** `fingerprint_policy = Reject` dan model embedding berubah.

**Solusi:**
```cpp
// Opsi A: AutoRebuild (re-embed seluruh memori aktif)
cfg.fingerprint_policy = FingerprintMismatchPolicy::AutoRebuild;

// Opsi B: Hapus folder search_index/ manual, lalu buka ulang
std::filesystem::remove_all("data/lam/memory/search_index");
std::filesystem::remove("data/lam/memory/embedding_fingerprint.json");
```

### 12.2 `ErrorEpistemicViolation` saat `supersede()`

**Gejala:** Supersede ditolak meski payload valid.

**Penyebab:** `hypothesis` mencoba supersede `user_fact` (proteksi LAM v2 Bab 4).

**Solusi:**
- Gunakan `CONTRADICT` (tambah record baru + link) sebagai gantinya
- Atau naikkan epistemik challenger ke `observation` / `user_fact`

### 12.3 `ErrorTemplateAbstract` saat `add()`

**Gejala:** `add("atomic", ...)` atau `add("memory.root", ...)` ditolak.

**Penyebab:** Template abstract tidak bisa diinstansiasi langsung.

**Solusi:** Pakai template konkret: `atomic.decision`, `atomic.fact`, `episode`, dll.

### 12.4 `ErrorValidationFailed` saat `add()`

**Gejala:** Payload ditolak dengan pesan "field wajib tidak diisi" atau "zona system dilarang".

**Penyebab umum:**
- Field `required: true` tidak diisi dan tidak punya default
- Input menyertakan blok `system` (dilindungi engine)
- Tipe field tidak cocok (mis. `int` diisi `string`)
- Enum value tidak dikenal

**Solusi:**
```cpp
// Cek template definition
const auto* tpl = store.templates().find("atomic.decision");
for (const auto& [k, spec] : tpl->metadata_fields) {
    if (spec.required) std::cout << "Wajib: metadata." << k << "\n";
}
```

### 12.5 `ErrorEmbeddingNotReady` saat `search()`

**Gejala:** Pencarian semantik gagal.

**Penyebab:** Adapter embedding belum `ready()`.

**Solusi:**
```cpp
if (!embedder->ready()) {
    embedder->initialize("config/embedding.json");
}
```

### 12.6 `ErrorTokenLimit` dari Embedding

**Gejala:** Embedding gagal karena teks terlalu panjang.

**Penyebab:** Token melebihi `model.n_ctx` atau `model.n_batch` di `embedding.json`.

**Solusi:**
- Naikkan `model.n_ctx` dan `model.n_batch` di config embedding
- Potong teks sebelum di-embed
- Engine **tidak** memotong teks secara diam-diam (by design)

### 12.7 Search Index Tidak Konsisten setelah Crash

**Gejala:** Hasil search tidak memuat record yang baru di-add.

**Penyebab:** `flush()` belum dipanggil saat crash.

**Solusi:**
```cpp
cfg.auto_flush_on_close = true;  // REKOMENDASI
// atau
store.flush();  // sebelum close()
```

Jika sudah terlanjur korup:
```cpp
store.rebuild_search_index();
```

### 12.8 Graf H-CSR Lambat

**Gejala:** `traverse()` memakan waktu lama.

**Penyebab umum:**
- `max_chunk_edges` terlalu kecil → banyak chunk kecil
- `chunk_cache_capacity` terlalu kecil → banyak disk read
- `max_depth` / `max_nodes` terlalu besar

**Solusi:**
```json
{
  "graph_csr": {
    "partition_nodes": 256,
    "max_chunk_edges": 512,
    "merge_threshold_edges": 192,
    "chunk_cache_capacity": 256
  }
}
```

### 12.9 `ErrorReadOnly` saat `add()` / `supersede()`

**Gejala:** Operasi tulis ditolak.

**Penyebab:** Store terbuka dalam mode read-only (fingerprint mismatch dengan policy `ReadOnlyNoSearch`).

**Solusi:**
- Perbaiki fingerprint (samakan model embedding dengan yang lama)
- Atau jalankan `rebuild_search_index()` setelah policy diganti

### 12.10 Episode Tidak Otomatis Diarsipkan

**Gejala:** Episode yatim tetap `active_deep`.

**Penyebab:** `auto_archive_orphan_episodes = false` di config.

**Solusi:**
```json
{
  "lifecycle": {
    "auto_archive_orphan_episodes": true
  }
}
```

### 12.11 `has_conflict` Tidak Aktif setelah `link(Contradicts)`

**Gejala:** Flag `has_conflict` tetap `false`.

**Penyebab:** Salah satu memory_id tidak ditemukan.

**Solusi:** Pastikan kedua ID valid dan sudah di-`add()` sebelum `link()`.

### 12.12 Performa `supersede()` Lambat untuk Rantai Panjang

**Gejala:** Supersede generasi ke-10+ sangat lambat.

**Penyebab:** Kaskade `supersede_depth` + 1 menelusuri seluruh leluhur.

**Solusi:**
- Pertimbangkan `supersede_archive_depth` lebih kecil (mis. 2)
- Atau gunakan `CONTRADICT` sebagai alternatif untuk pertentangan

---

## Ringkasan Cepat

```cpp
#include "memory/memory_store.hpp"
#include "memory/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

using namespace simulacrum::memory;

int main() {
    // 1. Setup
    engine::Runtime runtime;
    runtime.configure_engine(engine::EngineConfig{});
    auto embedder = std::make_shared<RuntimeEmbeddingAdapter>(runtime);
    embedder->initialize("config/embedding.json");

    MemoryConfig cfg = load_memory_config("config/memory.json");
    MemoryStore store;
    if (auto r = store.open(cfg, embedder); !r.ok()) return 1;

    // 2. Add Atomic + Episode
    auto ep = store.add("episode", {
        {"metadata", {{"topic_id", "T-0001"},
                      {"source_turns", {{"from_turn", 1}, {"to_turn", 10}}}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"},
                         {"time_label", "2026-11-16"},
                         {"title", "Desain Awal"},
                         {"summary", "Bahasan awal."},
                         {"events", {"A", "B"}}}}
    });

    auto m = store.add("atomic.decision", {
        {"metadata", {{"topic_id", "T-0001"},
                      {"domain", "Proyek"},
                      {"origin_episode_id", ep.value.system.memory_id}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"},
                         {"text", "Pakai H-CSR."}}}
    });

    // 3. Search
    MemorySearchQuery q;
    q.top_k = 5;
    auto sr = store.search("H-CSR", q);
    for (const auto& hit : sr.value.hits) {
        std::cout << store.render_record(hit.record) << "\n";
    }

    // 4. Supersede
    auto sup = store.supersede(m.value.system.memory_id, {
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"},
                         {"text", "Pakai H-CSR chunk 256."}}}
    });

    // 5. Cleanup
    store.flush();
    store.close();
    return 0;
}
```

---

## Referensi Lebih Lanjut

- **`modules/memory/examples/templates.lam_v2.json`** — Template bawaan LAM v2 lengkap
- **`tests/test_stage1.cpp`** — Unit test template registry & fingerprint guard
- **`tests/test_stage2.cpp`** — Unit test MainCoordinatorDB, ShardStoreManager, SearchIndexManager
- **`tests/test_stage3.cpp`** — Unit test HcsrGraphIndex (auto-split, auto-merge, BFS)
- **`tests/test_stage4.cpp`** — End-to-end test CRUD, supersede, anchor-scoped search, fingerprint mismatch
- **`docs/Desain-Dasar-LAMv2.md`** — Filosofi & arsitektur LAM v2 (4 sumbu memori, 4 posisi konteks)

---

Dokumen ini mencakup seluruh API publik `memory` dari perspektif consumer. Untuk pertanyaan spesifik atau bug, silakan merujuk ke test suite atau dokumentasi arsitektur internal.