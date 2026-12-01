# Panduan Lengkap Penggunaan `rag-store` untuk Developer

Dokumen ini ditujukan bagi developer yang ingin mengintegrasikan modul `rag-store` sebagai dependency di aplikasi mereka. Dokumen mencakup setup CMake, konsep arsitektur, seluruh API publik, pola penggunaan umum, hingga best practices dan troubleshooting.

---

## Daftar Isi

1. [Setup & Integrasi CMake](#1-setup--integrasi-cmake)
2. [Arsitektur & Konsep Kunci](#2-arsitektur--konsep-kunci)
3. [Konfigurasi JSON](#3-konfigurasi-json)
4. [Lifecycle & Thread Safety](#4-lifecycle--thread-safety)
5. [API CRUD Dasar](#5-api-crud-dasar)
6. [API Pencarian Vektor](#6-api-pencarian-vektor)
7. [Batch Operations](#7-batch-operations)
8. [Multi-Store Manager](#8-multi-store-manager)
9. [Mode Ephemeral RAM](#9-mode-ephemeral-ram)
10. [Error Handling & Status Codes](#10-error-handling--status-codes)
11. [Pola Umum & Best Practices](#11-pola-umum--best-practices)
12. [Troubleshooting](#12-troubleshooting)

---

## 1. Setup & Integrasi CMake

### 1.1 Menambahkan sebagai Dependency

`rag-store` diekspor sebagai target CMake `Simulacrum::RagStore` (alias dari library `rag-store`). Ada dua cara integrasi:

**Opsi A — Submodule di proyek monorepo (disarankan):**

```cmake
# Di CMakeLists.txt root proyek Anda
add_subdirectory(modules/rag-store)
```

**Opsi B — Standalone build:**

```bash
cd modules/rag-store
cmake -S . -B build
cmake --build build -j
```

### 1.2 Menghubungkan ke Target Aplikasi Anda

```cmake
add_executable(my_app src/main.cpp)

target_link_libraries(my_app PRIVATE
    Simulacrum::RagStore       # rag-store
    SQLite::SQLite3            # wajib (transitif, tapi eksplisit lebih aman)
)

target_compile_features(my_app PRIVATE cxx_std_17)
```

### 1.3 Header yang Perlu Di-include

Hanya header di `include/rag-store/` yang merupakan **API publik stabil**.

```cpp
// Facade utama & tipe data
#include "rag-store/rag_store.hpp"
#include "rag-store/store_config.hpp"
#include "rag-store/store_status.hpp"
#include "rag-store/store_types.hpp"
#include "rag-store/metadata.hpp"

// Multi-store manager (opsional)
#include "rag-store/store_manager.hpp"
```

### 1.4 Dependensi

`rag-store` hanya bergantung pada:
- **SQLite3** (wajib, untuk mode `Disk`)
- **C++17** standar (tidak ada dependensi library eksternal lain)

---

## 2. Arsitektur & Konsep Kunci

### 2.1 Namespace

```cpp
namespace simulacrum::rag {
    class RagStore;           // Facade utama
    class RagStoreManager;    // Multi-store manager
    class StoreLease;         // RAII lease untuk multi-store
    struct StoreConfig;       // Konfigurasi per-store
    struct ManagerConfig;     // Konfigurasi global manager
    struct UpsertRequest;     // Request penulisan
    struct SearchRequest;     // Request pencarian
    struct MetadataFilter;    // Filter metadata
    enum class StoreStatus;   // Kode status error
    enum class VectorPrecision;  // Float32/Float16/Int8
    enum class DistanceMetric;   // Cosine/DotProduct/Euclidean
    enum class StorageMode;      // Disk/EphemeralRam
    enum class FullPolicy;       // Reject/EvictOldest
}
```

### 2.2 Diagram Arsitektur

```text
                        ┌───────────────────────────────────────┐
                        │         RagStoreManager               │
                        │  • Global RAM budget & admission ctrl │
                        │  • LRU eviction & canonical db_path   │
                        │  • Mengeluarkan RAII StoreLease       │
                        └──────────────────┬────────────────────┘
                                           │ mengelola 1..N instance
                                           ▼
                        ┌───────────────────────────────────────┐
                        │         RagStore (Facade/PIMPL)       │
                        │  • Concurrency: std::shared_mutex     │
                        │  • CRUD, Batch, Search, Metadata API  │
                        └──────────┬────────────────┬───────────┘
                                   │                │
                ┌──────────────────▼───┐        ┌───▼──────────────────────────┐
                │     VectorTable      │        │    StorageBackend (iface)    │
                │ • Slot & free-list   │        ├──────────────────────────────┤
                │ • LRU slot order     │        │ 1) SqliteBackend (Disk)      │
                │ • LockedBuffer<vec>  │        │    • SQLite + dirty buffer   │
                │ • f32 / f16 / int8   │        │    • Atomic batch flush      │
                │ • Scoring (codec)    │        ├──────────────────────────────┤
                └──────────────────────┘        │ 2) EphemeralBackend (RAM)    │
                                                │    • LockedBuffer text_arena │
                                                │    • Compaction & secure_zero│
                                                └──────────────────────────────┘
```

### 2.3 Prinsip Desain

1. **RAM-Bounded by Design** — Setiap store dibatasi `max_ram_bytes`; seluruh kumpulan store dikelola di bawah `max_total_ram_bytes` dengan admission control & eviksi LRU.
2. **Dua Mode Penyimpanan** — `Disk` (SQLite + lazy persistence) untuk data persisten, `EphemeralRam` (murni RAM + mlock) untuk data sensitif.
3. **Vector Space Guard** — Dimensi, presisi, metrik, dan `space_id` dikunci per store agar vektor dari model berbeda tidak tercampur.
4. **Lazy Persistence** — Pada mode `Disk`, tulis ditampung di dirty buffer RAM lalu di-flush atomik saat melewati ambang batas.
5. **Error Handling Eksplisit** — Seluruh API publik mengembalikan `Result<T>` dengan `StoreStatus` dan pesan error yang jelas (tidak ada exception bocor).
6. **Thread-Safe** — `RagStore` memakai `std::shared_mutex` (baca paralel, tulis eksklusif); `RagStoreManager` memakai `std::mutex` internal.

---

## 3. Konfigurasi JSON

### 3.1 `StoreConfig` (Per-Store)

```json
{
  "store": {
    "storage_mode": "disk",
    "db_path": "/absolute/path/to/store.sqlite",
    "lock_memory": false,
    "strict_mlock": true,
    "dimension": 768,
    "precision": "float16",
    "metric": "cosine",
    "space_id": "embeddinggemma@v2",
    "max_ram_bytes": 20971520,
    "max_entries": 0,
    "full_policy": "reject",
    "sqlite_cache_kb": 1024,
    "sqlite_busy_timeout_ms": 3000,
    "journal_mode": "truncate",
    "flush_threshold_ops": 64,
    "flush_threshold_bytes": 1048576,
    "auto_flush_on_close": true
  }
}
```

**Field penting:**

| Field | Nilai | Keterangan |
|-------|-------|------------|
| `storage_mode` | `disk` / `ephemeral_ram` | Mode penyimpanan. `disk` wajib isi `db_path`; `ephemeral_ram` wajib kosongkan `db_path`. |
| `db_path` | absolute path | Lokasi file SQLite. Direktori induk dibuat otomatis. |
| `dimension` | `0` = auto-lock | Dimensi vektor. `0` akan dikunci saat `upsert()` pertama. |
| `precision` | `float32` / `float16` / `int8` | Presisi penyimpanan vektor. `float16` menghemat ~50% RAM, `int8` ~75%. |
| `metric` | `cosine` / `dot` / `euclidean` | Metrik jarak. **Skor lebih besar = lebih mirip** untuk semua metrik. |
| `space_id` | string bebas | Identitas ruang embedding (mis. fingerprint model). Mencegah pencampuran vektor beda model. |
| `max_ram_bytes` | byte | Anggaran RAM maksimum untuk store ini. |
| `max_entries` | `0` = hitung otomatis | Batas jumlah entri. Jika `0`, dihitung dari `max_ram_bytes`. |
| `full_policy` | `reject` / `evict_oldest` | Kebijakan saat penuh. `reject` tolak insert baru; `evict_oldest` hapus LRU tertua. |
| `lock_memory` | `true` / `false` | Aktifkan `mlock`/`VirtualLock` agar tidak di-swap. |
| `strict_mlock` | `true` / `false` | Jika `true`, gagal `open()` saat mlock ditolak OS. Jika `false`, fallback aman. |
| `flush_threshold_ops` | integer | Auto-flush setelah N operasi tulis. |
| `flush_threshold_bytes` | byte | Auto-flush setelah dirty buffer mencapai ukuran ini. |
| `auto_flush_on_close` | `true` / `false` | Auto-flush saat `close()` dipanggil. |
| `journal_mode` | `truncate` / `wal` | Mode journal SQLite. `truncate` aman untuk FUSE Android/Linux. |

### 3.2 `ManagerConfig` (Global Multi-Store)

```json
{
  "manager": {
    "max_total_ram_bytes": 41943040,
    "flush_on_evict": true,
    "allow_ephemeral_evict": false,
    "default_store": {
      "precision": "float16",
      "metric": "cosine",
      "max_ram_bytes": 20971520
    }
  }
}
```

| Field | Keterangan |
|-------|------------|
| `max_total_ram_bytes` | Anggaran RAM global untuk seluruh store yang dikelola manager. |
| `flush_on_evict` | Jika `true`, store `Disk` di-flush sebelum di-evict LRU. |
| `allow_ephemeral_evict` | Jika `false` (default), store `EphemeralRam` **tidak pernah** di-evict LRU. |
| `default_store` | Nilai default `StoreConfig` yang diwarisi saat `acquire(store_id)` tanpa config eksplisit. |

---

## 4. Lifecycle & Thread Safety

### 4.1 Pola Inisialisasi Standar (Single Store)

```cpp
#include "rag-store/rag_store.hpp"
using namespace simulacrum::rag;

int main() {
    StoreConfig cfg;
    cfg.db_path       = "/data/app/vectors.sqlite";
    cfg.dimension     = 768;
    cfg.precision     = VectorPrecision::Float16;
    cfg.metric        = DistanceMetric::Cosine;
    cfg.space_id      = "embeddinggemma@v2";
    cfg.max_ram_bytes = 20ull * 1024ull * 1024ull;  // 20 MB

    RagStore store;
    if (auto r = store.open(cfg); !r) {
        std::cerr << "Gagal buka store: " << r.error_message << "\n";
        return 1;
    }

    // ... gunakan store ...

    store.flush();   // opsional, auto-flush saat close() jika auto_flush_on_close=true
    store.close();
    return 0;
}
```

### 4.2 Thread Safety

- **`RagStore`** memakai `std::shared_mutex`:
  - Operasi **baca** (`get`, `exists`, `find_by_metadata`, `search`, `stats`, `is_open`) → **paralel** antar-thread.
  - Operasi **tulis** dan **lifecycle** (`open`, `close`, `flush`, `upsert`, `upsert_batch`, `remove`, `remove_by_filter`, `clear`) → **eksklusif**.
- **`RagStoreManager`** memakai `std::mutex` internal untuk registrasi, LRU, dan admission control.
- Satu instance `RagStore` **boleh** dipakai dari banyak thread secara bersamaan.

### 4.3 Shutdown Aman

```cpp
store.close();  // Idempotent, aman dipanggil berkali-kali
```

Saat `close()` dipanggil:
1. Jika `auto_flush_on_close = true` dan ada pending writes → flush otomatis.
2. Backend ditutup, `VectorTable` dibersihkan.
3. Seluruh slot vektor di-`secure_zero` (untuk mode `EphemeralRam`).

---

## 5. API CRUD Dasar

### 5.1 Upsert (Insert atau Update)

```cpp
UpsertRequest req;
req.id        = "doc-001";                  // kosong = auto-generate (rec_0, rec_1, ...)
req.embedding = {0.9f, 0.1f, 0.0f, 0.0f};   // wajib non-empty, semua elemen finite
req.text      = "Dokumen pertama tentang CMake";  // opsional (boleh std::nullopt)
req.metadata  = {{"type", "doc"}, {"lang", "id"}};

auto result = store.upsert(req);
if (!result.ok()) {
    std::cerr << "Upsert gagal: " << result.error_message << "\n";
    return;
}

std::cout << "ID: " << result.value.id
          << ", inserted: " << (result.value.inserted ? "true" : "false (update)") << "\n";
```

**Catatan penting:**
- Jika `dimension == 0` saat `open()`, dimensi dikunci otomatis saat `upsert()` pertama berhasil.
- Vektor dengan dimensi berbeda setelah auto-lock akan ditolak dengan `ErrorDimensionMismatch`.
- ID yang sudah ada → update in-place (slot dipindah ke ekor LRU).
- ID baru → insert (alokasi slot baru, atau evict LRU tertua jika `full_policy = evict_oldest`).

### 5.2 Get (Baca Record)

```cpp
auto result = store.get("doc-001", /*include_embedding=*/true);
if (!result.ok()) {
    std::cerr << "Get gagal: " << result.error_message << "\n";
    return;
}

const auto& rec = result.value;
std::cout << "ID: " << rec.id << "\n";
std::cout << "Text: " << rec.text.value_or("<none>") << "\n";
std::cout << "Metadata: ";
for (const auto& [k, v] : rec.metadata) {
    std::cout << k << "=" << v << " ";
}
std::cout << "\nEmbedding dim: " << rec.embedding.size() << "\n";
std::cout << "Created: " << rec.created_at << ", Updated: " << rec.updated_at << "\n";
```

### 5.3 Exists (Cek Keberadaan)

```cpp
auto result = store.exists("doc-001");
if (result.ok() && result.value) {
    std::cout << "Record ada\n";
}
```

### 5.4 Remove (Hapus Record)

```cpp
auto result = store.remove("doc-001");
if (result.ok()) {
    std::cout << "Terhapus: " << (result.value ? "true" : "false (tidak ada)") << "\n";
}
```

### 5.5 Remove by Filter (Hapus Massal)

```cpp
MetadataFilter filter;
filter.equals("status", "deprecated");

auto result = store.remove_by_filter(filter);
if (result.ok()) {
    std::cout << "Terhapus: " << result.value << " record\n";
}
```

**Catatan:** Filter kosong ditolak dengan `ErrorInvalidConfig`. Gunakan `clear()` untuk menghapus semua.

### 5.6 Clear (Hapus Semua)

```cpp
auto result = store.clear();
if (!result.ok()) {
    std::cerr << "Clear gagal: " << result.error_message << "\n";
}
```

**Catatan:** `clear()` menghapus seluruh entri tetapi **mempertahankan dimensi yang sudah terkunci** dan `max_entries_limit_`.

### 5.7 Find by Metadata (Query Metadata)

```cpp
MetadataFilter filter;
filter.equals("type", "doc").in("lang", {"id", "en"});

auto result = store.find_by_metadata(filter, /*limit=*/100, /*offset=*/0);
if (!result.ok()) {
    std::cerr << "Find gagal: " << result.error_message << "\n";
    return;
}

for (const auto& rec : result.value) {
    std::cout << rec.id << ": " << rec.text.value_or("<no text>") << "\n";
}
```

**Catatan:**
- `limit = 0` → kembalikan kosong.
- `offset >= jumlah hasil` → kembalikan kosong.
- Filter kosong → kembalikan semua record (tanpa filter).

---

## 6. API Pencarian Vektor

### 6.1 Pencarian Dasar

```cpp
SearchRequest req;
req.query_vector     = {1.0f, 0.0f, 0.0f, 0.0f};  // wajib non-empty, finite, dimensi cocok
req.top_k            = 5;                          // wajib > 0
req.min_score        = 0.5f;                       // saring hasil di bawah skor ini
req.include_text     = true;
req.include_metadata = true;
req.include_embedding = false;                     // hemat RAM jika tidak perlu

auto result = store.search(req, /*collect_metrics=*/true);
if (!result.ok()) {
    std::cerr << "Search gagal: " << result.error_message << "\n";
    return;
}

std::cout << "Scanned: " << result.value.scanned_count
          << ", elapsed: " << result.value.elapsed_ms << " ms\n";

for (const auto& hit : result.value.hits) {
    std::cout << "  " << hit.id
              << " score=" << hit.score
              << " text=" << hit.text.value_or("<none>") << "\n";
}
```

### 6.2 Pencarian dengan Filter Metadata

```cpp
SearchRequest req;
req.query_vector = query_embedding;
req.top_k        = 10;
req.filter.equals("status", "active")
          .in("type", {"project", "semantic"})
          .not_equals("lang", "de");

auto result = store.search(req);
```

**Catatan:**
- Filter metadata dijalankan **sebelum** scoring vektor (pre-filtering).
- Hanya slot yang lolos filter yang di-scoring → lebih cepat untuk dataset besar.
- Dirty read: hasil mencakup data di dirty buffer (belum flush) dan konsisten dengan data di disk.

### 6.3 Metrik Jarak

Untuk seluruh metrik, **skor lebih besar berarti lebih mirip**:

| Metrik | Rumus | Rentang Skor |
|--------|-------|--------------|
| `Cosine` | `(q · v) / (‖q‖ ‖v‖)` | `[-1, 1]` (untuk vektor ternormalisasi: `[0, 1]`) |
| `DotProduct` | `q · v` | `(-∞, ∞)` |
| `Euclidean` | `1 / (1 + ‖q - v‖₂)` | `(0, 1]` |

### 6.4 Presisi Vektor & Trade-off

| Presisi | Ukuran/Dim | Akurasi | Hemat RAM |
|---------|------------|---------|-----------|
| `Float32` | 4 byte | Penuh | 0% |
| `Float16` | 2 byte | Sangat baik | ~50% |
| `Int8` | 1 byte + 4 byte scale/slot | Baik | ~75% |

**Rekomendasi:** Gunakan `Float16` untuk sebagian besar kasus. `Int8` cocok untuk dataset sangat besar dengan toleransi akurasi rendah.

---

## 7. Batch Operations

### 7.1 Batch Upsert

```cpp
BatchUpsertRequest batch;
batch.requests.push_back({"doc-1", {0.9f, 0.1f, 0.0f, 0.0f}, "Panduan CMake", {{"topic", "build"}}});
batch.requests.push_back({"doc-2", {0.1f, 0.9f, 0.0f, 0.0f}, std::nullopt, {{"topic", "memory"}}});
batch.requests.push_back({"bad",  {1.0f, 0.0f},              "salah dimensi", {}});  // akan gagal

auto result = store.upsert_batch(batch);
if (!result.ok()) {
    std::cerr << "Batch gagal total: " << result.error_message << "\n";
    return;
}

std::cout << "Sukses: " << result.value.successful_count()
          << ", Gagal: " << result.value.failed_count() << "\n";

for (const auto& item : result.value.items) {
    if (item.ok()) {
        std::cout << "  [" << item.input_index << "] " << item.id
                  << (item.inserted ? " (insert)" : " (update)") << "\n";
    } else {
        std::cout << "  [" << item.input_index << "] GAGAL: "
                  << store_status_name(item.status) << " - " << item.error_message << "\n";
    }
}
```

**Catatan:**
- Batch kosong ditolak dengan `ErrorInvalidConfig`.
- Error per item **diisolasi** — item lain tetap diproses.
- Auto-flush berjalan inkremental di tengah batch jika ambang tercapai.

### 7.2 Auto-Generate ID

Jika `UpsertRequest::id` kosong, `rag-store` membuat ID unik otomatis (`rec_0`, `rec_1`, ...):

```cpp
UpsertRequest req;
// req.id dibiarkan kosong
req.embedding = {1.0f, 0.0f, 0.0f, 0.0f};
req.text      = "Auto ID";

auto result = store.upsert(req);
if (result.ok()) {
    std::cout << "ID otomatis: " << result.value.id << "\n";  // mis. "rec_0"
}
```

---

## 8. Multi-Store Manager

### 8.1 Konsep

`RagStoreManager` mengelola beberapa database secara bersamaan dalam batas `max_total_ram_bytes`:

- **Admission control** — sebelum membuka DB baru, estimasi RAM dibutuhkan.
- **LRU eviction** — jika anggaran penuh, store idle dievict (kecuali `EphemeralRam` jika `allow_ephemeral_evict = false`).
- **StoreLease (RAII)** — proteksi akses; store yang sedang di-lease **tidak pernah di-evict**.
- **Path canonicalization** — satu file SQLite hanya boleh dibuka oleh satu `store_id`.

### 8.2 Pola Penggunaan

```cpp
#include "rag-store/store_manager.hpp"
using namespace simulacrum::rag;

RagStoreManager mgr;
ManagerConfig mcfg;
mcfg.max_total_ram_bytes = 40ull * 1024ull * 1024ull;  // 40 MB global
mcfg.flush_on_evict      = true;
mcfg.allow_ephemeral_evict = false;  // aman: ephemeral tidak di-evict diam-diam

if (auto r = mgr.configure(mcfg); !r) {
    std::cerr << "Configure gagal: " << r.error_message << "\n";
    return 1;
}

// Acquire store "memories" dengan config eksplisit
StoreConfig mem_cfg;
mem_cfg.db_path       = "/data/memories.sqlite";
mem_cfg.dimension     = 768;
mem_cfg.precision     = VectorPrecision::Float16;
mem_cfg.metric        = DistanceMetric::Cosine;
mem_cfg.space_id      = "embed-v2";
mem_cfg.max_ram_bytes = 20ull * 1024ull * 1024ull;

{
    auto lease_res = mgr.acquire("memories", mem_cfg);
    if (!lease_res) {
        std::cerr << "Acquire gagal: " << lease_res.error_message << "\n";
        return 1;
    }
    auto& store = *lease_res.value;  // operator* atau operator->
    store.upsert({"id-1", vec, "isi memori", {{"topic", "cpp"}}});
}  // StoreLease keluar scope -> store menjadi idle & aman untuk eviksi LRU

// Acquire store lain dengan default_store_config dari manager
{
    auto lease_res = mgr.acquire("docs");  // pakai default_store_config
    if (lease_res) {
        lease_res.value->upsert({"d1", vec, "dokumen", {}});
    }
}

// Flush semua store
mgr.flush_all();

// Shutdown (tutup semua store)
mgr.shutdown();
```

### 8.3 Proteksi StoreLease

```cpp
auto lease = mgr.acquire("s1", cfg);
// lease.value.get() -> RagStore*
// lease.value->upsert(...)  // operator->
// (*lease.value).stats()    // operator*

// Store dengan active_leases > 0 TIDAK PERNAH di-evict
// Store dengan active_leases > 0 TIDAK BISA ditutup paksa (close_store -> ErrorBusy)
```

### 8.4 Validasi Konfigurasi Saat Re-Acquire

Jika `store_id` sudah aktif, re-acquire memvalidasi kesesuaian:
- `storage_mode`
- `lock_memory`
- `dimension` (jika keduanya > 0)
- `precision`
- `metric`
- `space_id` (jika keduanya non-empty)

Ketidakcocokan → `ErrorDimensionMismatch`, `ErrorPrecisionMismatch`, `ErrorSpaceMismatch`, atau `ErrorInvalidConfig`.

### 8.5 Pencegahan Duplikasi Path

```cpp
// File SQLite yang sama tidak boleh dibuka oleh dua store_id berbeda
auto l1 = mgr.acquire("store_1", cfg);  // cfg.db_path = "/data/shared.sqlite"
auto l2 = mgr.acquire("store_2", cfg);  // cfg.db_path sama -> ErrorBusy
```

---

## 9. Mode Ephemeral RAM

### 9.1 Konsep

Mode `EphemeralRam` menyimpan **seluruh data di RAM** tanpa membuat file apa pun di disk:
- Vektor, teks, dan metadata semuanya di-`mlock` (jika `lock_memory = true`).
- Data di-wipe dengan `secure_zero` saat dihapus atau `close()`.
- `flush()` bersifat *no-op*.
- Cocok untuk data sensitif (kunci, token, sesi sementara).

### 9.2 Pola Penggunaan

```cpp
StoreConfig mem_cfg;
mem_cfg.storage_mode  = StorageMode::EphemeralRam;
mem_cfg.lock_memory   = true;
mem_cfg.strict_mlock  = false;  // fallback aman jika RLIMIT_MEMLOCK kecil
mem_cfg.dimension     = 768;
mem_cfg.max_ram_bytes = 32ull * 1024ull * 1024ull;  // 32 MB

RagStore temp_store;
if (auto r = temp_store.open(mem_cfg); !r) {
    if (r.status == StoreStatus::ErrorMemoryLockFailed) {
        std::cerr << "mlock gagal (RLIMIT_MEMLOCK terlalu kecil)\n";
    }
    return 1;
}

// Gunakan seperti biasa
temp_store.upsert({"secret", vec, "token rahasia", {{"env", "prod"}}});

// Tidak ada file yang dibuat di disk
// Data hilang saat close() atau program exit
temp_store.close();
```

### 9.3 Helper `open_in_memory()`

```cpp
StoreConfig cfg;
cfg.dimension = 768;
cfg.max_ram_bytes = 16ull * 1024ull * 1024ull;

RagStore store;
store.open_in_memory(cfg);  // otomatis memaksa storage_mode=EphemeralRam
```

### 9.4 Kompaksi Arena

Pada mode `EphemeralRam`, teks dan metadata disimpan di arena kontinu (`text_arena_`). Saat fragmentasi melebihi batas (ukuran arena > 8 KB dan > 2× live bytes), arena dipadatkan otomatis.

---

## 10. Error Handling & Status Codes

### 10.1 Memeriksa Hasil

```cpp
auto result = store.upsert(req);
if (!result.ok()) {
    std::cerr << "Status: " << store_status_name(result.status) << "\n";
    std::cerr << "Pesan: " << result.error_message << "\n";
    return;
}
```

### 10.2 Daftar Status Code

| Status | Keterangan |
|--------|------------|
| `Success` | Operasi berhasil |
| `ErrorInvalidConfig` | Konfigurasi/request tidak valid |
| `ErrorNotOpen` | Store belum dibuka atau sudah ditutup |
| `ErrorDatabaseOpenFailed` | Gagal membuka file SQLite |
| `ErrorDimensionMismatch` | Dimensi vektor tidak cocok dengan store |
| `ErrorPrecisionMismatch` | Presisi tidak cocok (saat re-acquire manager) |
| `ErrorSpaceMismatch` | `space_id` tidak cocok (saat re-acquire manager) |
| `ErrorDatabaseFull` | Store penuh dan `full_policy = reject` |
| `ErrorMemoryBudgetExceeded` | Payload melebihi `max_ram_bytes` (EphemeralRam) atau anggaran manager |
| `ErrorMemoryLockFailed` | `mlock` ditolak OS saat `strict_mlock = true` |
| `ErrorNotFound` | Record tidak ditemukan |
| `ErrorBusy` | Store sedang di-lease / path DB sudah dipakai store_id lain |
| `ErrorShutdown` | Manager sudah di-shutdown |
| `ErrorIo` | Error I/O SQLite (termasuk korup, trigger abort, dll) |
| `ErrorInternal` | Error internal tak terduga |

### 10.3 Pola Error yang Umum

**1. Dimensi berubah setelah auto-lock:**
```cpp
store.upsert({"a", {1.0f, 0.0f, 0.0f, 0.0f}, "4D", {}});  // auto-lock ke dim=4
store.upsert({"b", {1.0f, 0.0f}, "2D", {}});  // -> ErrorDimensionMismatch
```

**2. Store penuh dengan `full_policy = reject`:**
```cpp
cfg.max_entries = 2;
cfg.full_policy = FullPolicy::Reject;
store.open(cfg);
store.upsert({"a", vec, "1", {}});
store.upsert({"b", vec, "2", {}});
store.upsert({"c", vec, "3", {}});  // -> ErrorDatabaseFull
```

**3. Payload terlalu besar di EphemeralRam:**
```cpp
cfg.max_ram_bytes = 16 * 1024;
store.open(cfg);
store.upsert({"huge", vec, std::string(100 * 1024, 'x'), {}});
// -> ErrorMemoryBudgetExceeded
```

---

## 11. Pola Umum & Best Practices

### 11.1 Integrasi dengan `runtime-engine`

```cpp
#include "runtime-engine/runtime.hpp"
#include "rag-store/rag_store.hpp"

using namespace simulacrum::rag;

// 1. Embed teks dengan runtime-engine
llamaseed::engine::Runtime runtime;
runtime.configure_engine("config/runtime.json");
auto emb_result = runtime.embed("config/embedding.json", "teks untuk diindeks");
if (!emb_result.ok()) { /* handle error */ }

// 2. Simpan ke rag-store dengan space_id dari identity embedding
StoreConfig cfg;
cfg.db_path   = "/data/index.sqlite";
cfg.dimension = emb_result.value.dimension;
cfg.precision = VectorPrecision::Float16;
cfg.metric    = DistanceMetric::Cosine;
cfg.space_id  = emb_result.value.identity.to_string();  // kunci integritas ruang!
cfg.max_ram_bytes = 20ull * 1024ull * 1024ull;

RagStore store;
store.open(cfg);
store.upsert({"doc-1", emb_result.value.values, "teks asli", {{"type", "doc"}}});

// 3. Query dengan embedding yang sama
auto query_emb = runtime.embed("config/embedding.json", "query pencarian");
SearchRequest req;
req.query_vector = query_emb.value.values;
req.top_k        = 5;
auto hits = store.search(req);
```

**PENTING:** Selalu gunakan `identity.to_string()` sebagai `space_id` untuk mencegah pencampuran vektor dari model embedding berbeda.

### 11.2 Aplikasi RAG (Retrieval-Augmented Generation)

```cpp
class RagPipeline {
    RagStore store_;
public:
    RagPipeline(const StoreConfig& cfg) { store_.open(cfg); }

    std::vector<std::string> retrieve(const std::vector<float>& query_vec, size_t top_k) {
        SearchRequest req;
        req.query_vector = query_vec;
        req.top_k        = top_k;
        req.filter.equals("status", "active");

        auto result = store_.search(req);
        if (!result.ok()) return {};

        std::vector<std::string> contexts;
        for (const auto& hit : result.value.hits) {
            if (hit.text) contexts.push_back(*hit.text);
        }
        return contexts;
    }

    void index(const std::string& id, const std::vector<float>& vec,
               const std::string& text, const MetadataMap& meta) {
        store_.upsert({id, vec, text, meta});
    }
};
```

### 11.3 Multi-Tenant dengan Manager

```cpp
class MultiTenantVectorDB {
    RagStoreManager mgr_;
public:
    MultiTenantVectorDB(size_t global_ram_budget) {
        ManagerConfig mcfg;
        mcfg.max_total_ram_bytes = global_ram_budget;
        mcfg.flush_on_evict      = true;
        mgr_.configure(mcfg);
    }

    void index_for_tenant(const std::string& tenant_id,
                          const std::string& doc_id,
                          const std::vector<float>& vec,
                          const std::string& text) {
        StoreConfig cfg;
        cfg.db_path       = "/data/tenants/" + tenant_id + ".sqlite";
        cfg.dimension     = static_cast<int32_t>(vec.size());
        cfg.precision     = VectorPrecision::Float16;
        cfg.max_ram_bytes = 10ull * 1024ull * 1024ull;

        auto lease = mgr_.acquire(tenant_id, cfg);
        if (!lease) return;
        lease.value->upsert({doc_id, vec, text, {{"tenant", tenant_id}}});
    }
};
```

### 11.4 Auto-Flush & Ketahanan Crash

```cpp
StoreConfig cfg;
cfg.db_path              = "/data/important.sqlite";
cfg.flush_threshold_ops  = 64;          // flush setiap 64 operasi
cfg.flush_threshold_bytes = 1024 * 1024; // atau setiap 1 MB dirty
cfg.auto_flush_on_close  = true;        // flush saat close()

RagStore store;
store.open(cfg);

// upsert() dan remove() otomatis flush saat ambang tercapai
// Jika auto-flush gagal, data tetap aman di dirty buffer RAM
// dan bisa di-retry dengan memanggil flush() manual

store.upsert({/* ... */});
if (store.stats().pending_writes > 0) {
    // Masih ada data di dirty buffer
    store.flush();  // retry manual
}
```

### 11.5 Pagination untuk Query Metadata

```cpp
MetadataFilter filter;
filter.equals("category", "tech");

size_t page_size = 50;
for (size_t offset = 0; ; offset += page_size) {
    auto result = store.find_by_metadata(filter, page_size, offset);
    if (!result.ok() || result.value.empty()) break;

    for (const auto& rec : result.value) {
        // proses rec
    }

    if (result.value.size() < page_size) break;  // halaman terakhir
}
```

### 11.6 Pre-Warm Store dengan `preload`

```cpp
// Buka store di startup agar request pertama tidak kena latency load
RagStore store;
store.open(cfg);
// store.stats().entry_count menunjukkan jumlah entri yang sudah dimuat ke RAM
```

---

## 12. Troubleshooting

### 12.1 `ErrorInvalidConfig` saat `open()`

**Gejala:** `open()` gagal dengan pesan "max_ram_bytes is too small" atau "db_path must be an absolute path".

**Penyebab umum:**
- `db_path` relatif (harus absolute).
- `max_ram_bytes` lebih kecil dari `sqlite_cache_kb * 1024 + flush_threshold_bytes + 1 entry`.
- `sqlite_cache_kb <= 0` atau `sqlite_busy_timeout_ms < 0`.

**Solusi:**
```cpp
StoreConfig cfg;
cfg.db_path = "/absolute/path/store.sqlite";  // WAJIB absolute
cfg.sqlite_cache_kb = 1024;
cfg.flush_threshold_bytes = 1024 * 1024;
cfg.max_ram_bytes = std::max<size_t>(
    20ull * 1024ull * 1024ull,  // minimal 20 MB
    (cfg.sqlite_cache_kb * 1024ull) + cfg.flush_threshold_bytes + 1024
);
```

### 12.2 `ErrorDimensionMismatch` saat `upsert()`

**Gejala:** Upsert gagal setelah insert pertama berhasil.

**Penyebab:** Dimensi vektor tidak cocok dengan dimensi yang sudah terkunci (auto-lock atau eksplisit).

**Solusi:**
- Pastikan semua vektor yang di-upsert memiliki dimensi yang sama.
- Jika perlu ganti dimensi, buat store baru dengan `dimension` eksplisit atau hapus file SQLite lama.

### 12.3 `ErrorDatabaseFull` atau `ErrorMemoryBudgetExceeded`

**Gejala:** Insert baru ditolak.

**Penyebab:**
- `max_entries` tercapai dan `full_policy = reject`.
- `max_ram_bytes` tercapai (mode `EphemeralRam`).

**Solusi:**
- Naikkan `max_ram_bytes` atau `max_entries`.
- Ganti `full_policy` ke `evict_oldest` (hati-hati: data lama akan dihapus).
- Untuk `EphemeralRam`, single entry yang melebihi seluruh `max_ram_bytes` akan ditolak tanpa menghapus data lama (by design).

### 12.4 `ErrorMemoryLockFailed`

**Gejala:** `open()` gagal saat `lock_memory = true` dan `strict_mlock = true`.

**Penyebab:** Batas `RLIMIT_MEMLOCK` OS terlalu kecil.

**Solusi:**
```bash
# Linux: naikkan batas mlock
ulimit -l unlimited
# atau di /etc/security/limits.conf:
# * soft memlock unlimited
# * hard memlock unlimited
```

Atau set `strict_mlock = false` untuk fallback aman (data tetap di RAM tapi boleh di-swap).

### 12.5 `ErrorBusy` saat `acquire()` di Manager

**Gejala:** `mgr.acquire("s2", cfg)` gagal dengan "Database path ... is already open under store_id 's1'".

**Penyebab:** File SQLite yang sama sudah dibuka oleh `store_id` lain.

**Solusi:**
- Tutup `store_id` pertama dengan `mgr.close_store("s1")` sebelum membuka yang baru.
- Atau gunakan `store_id` berbeda dengan path DB berbeda.

### 12.6 Data Hilang setelah `close()` Tanpa `flush()`

**Gejala:** Data yang di-upsert tidak muncul setelah reopen.

**Penyebab:** `auto_flush_on_close = false` dan `flush()` tidak dipanggil manual.

**Solusi:**
```cpp
cfg.auto_flush_on_close = true;  // REKOMENDASI
// atau
store.flush();  // sebelum close()
store.close();
```

### 12.7 `ErrorIo` saat `flush()`

**Gejala:** `flush()` gagal dengan pesan SQLite error.

**Penyebab:** Trigger SQLite, disk penuh, atau file korup.

**Solusi:**
- `flush()` dirancang **tahan rollback** — `pending_upserts_` dan `pending_deletes_` **tidak dihapus** saat gagal.
- Cukup perbaiki penyebab (mis. hapus trigger) lalu panggil `flush()` ulang.
- Data di dirty buffer tetap aman dan konsisten (dirty read).

### 12.8 Performa Pencarian Lambat

**Gejala:** `search()` memakan waktu lama.

**Penyebab umum:**
- Banyak entri di store (pencarian exact scan O(n)).
- Filter metadata kompleks.
- `include_embedding = true` (beban I/O tambahan).

**Solusi:**
- Gunakan filter metadata untuk mempersempit kandidat sebelum scoring.
- Set `include_embedding = false` jika tidak perlu.
- Pertimbangkan `Float16` atau `Int8` untuk mengurangi beban memori.
- Untuk dataset sangat besar, pertimbangkan partisi ke beberapa store via `RagStoreManager`.

### 12.9 `EphemeralRam` Membuat File di Disk

**Gejala:** Ada file `.sqlite` di direktori padahal pakai `EphemeralRam`.

**Penyebab:** `db_path` tidak dikosongkan.

**Solusi:**
```cpp
StoreConfig cfg;
cfg.storage_mode = StorageMode::EphemeralRam;
cfg.db_path.clear();  // WAJIB kosong untuk EphemeralRam
```

Atau gunakan helper `store.open_in_memory(cfg)`.

### 12.10 `space_id` Mismatch saat Reopen

**Gejala:** `open()` gagal dengan `ErrorSpaceMismatch`.

**Penyebab:** `space_id` di config berbeda dengan yang tersimpan di `store_meta` SQLite.

**Solusi:**
- Pastikan `space_id` konsisten antar session.
- Jika memang ingin ganti model embedding, buat store baru dengan path berbeda atau hapus file SQLite lama.
- Kosongkan `space_id` di config untuk membaca dari DB (tidak memvalidasi).

---

## Ringkasan Cepat

```cpp
#include "rag-store/rag_store.hpp"
using namespace simulacrum::rag;

int main() {
    // 1. Buka store
    StoreConfig cfg;
    cfg.db_path       = "/data/vectors.sqlite";
    cfg.dimension     = 0;  // auto-lock
    cfg.precision     = VectorPrecision::Float16;
    cfg.metric        = DistanceMetric::Cosine;
    cfg.max_ram_bytes = 20ull * 1024ull * 1024ull;

    RagStore store;
    if (auto r = store.open(cfg); !r) return 1;

    // 2. Upsert
    store.upsert({"id-1", {1.0f, 0.0f, 0.0f, 0.0f}, "teks", {{"k", "v"}}});

    // 3. Search
    SearchRequest req;
    req.query_vector = {1.0f, 0.0f, 0.0f, 0.0f};
    req.top_k        = 5;
    if (auto sr = store.search(req); sr.ok()) {
        for (const auto& hit : sr.value.hits) {
            // hit.id, hit.score, hit.text, hit.metadata
        }
    }

    // 4. Cleanup
    store.flush();
    store.close();
    return 0;
}
```

---

## Referensi Lebih Lanjut

- **CONFIGURATION.md** — Detail setiap field JSON dan validasinya.
- **USAGE.md** — Contoh penggunaan API yang lebih ringkas.
- **tests/test_usage.cpp** — Contoh end-to-end yang bisa dijalankan.
- **tests/test_audit_suite.cpp** — Suite audit ketahanan (rollback, adversarial, stress test).
- **docs/rag-store.md** — Dokumentasi arsitektur internal (untuk kontributor).

---

Dokumen ini mencakup seluruh API publik `rag-store` dari perspektif consumer. Untuk pertanyaan spesifik atau bug, silakan merujuk ke test suite atau dokumentasi arsitektur internal.
