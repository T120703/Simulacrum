# Panduan Lengkap Penggunaan `runtime-engine` untuk Developer

Dokumen ini ditujukan bagi developer yang ingin mengintegrasikan modul `runtime-engine` sebagai dependency di aplikasi mereka. Dokumen mencakup setup CMake, konsep arsitektur, seluruh API publik, pola penggunaan umum, hingga best practices dan troubleshooting.

---

## Daftar Isi

1. [Setup & Integrasi CMake](#1-setup--integrasi-cmake)
2. [Arsitektur & Konsep Kunci](#2-arsitektur--konsep-kunci)
3. [Konfigurasi 3 Lapisan](#3-konfigurasi-3-lapisan)
4. [Lifecycle & Thread Safety](#4-lifecycle--thread-safety)
5. [API Generasi Teks (LLM)](#5-api-generasi-teks-llm)
6. [API Embedding](#6-api-embedding)
7. [Batch Generation (Hybrid)](#7-batch-generation-hybrid)
8. [API Speech (STT & TTS)](#8-api-speech-stt--tts)
9. [Manajemen Sesi & KV-Cache](#9-manajemen-sesi--kv-cache)
10. [Error Handling & Status Codes](#10-error-handling--status-codes)
11. [Pola Umum & Best Practices](#11-pola-umum--best-practices)
12. [Troubleshooting](#12-troubleshooting)

---

## 1. Setup & Integrasi CMake

### 1.1 Menambahkan sebagai Dependency

`runtime-engine` diekspor sebagai target CMake `LlamaSeed::Engine` (alias dari library `runtime-engine`). Ada dua cara integrasi:

**Opsi A — Submodule di proyek monorepo (disarankan):**

```cmake
# Di CMakeLists.txt root proyek Anda
add_subdirectory(modules/runtime-engine)
```

**Opsi B — Standalone build:**

```bash
cd modules/runtime-engine
cmake -S . -B build
cmake --build build -j
```

### 1.2 Menghubungkan ke Target Aplikasi Anda

```cmake
add_executable(my_app src/main.cpp)

target_link_libraries(my_app PRIVATE
    LlamaSeed::Engine          # runtime-engine
    nlohmann_json::nlohmann_json  # opsional, hanya jika Anda parse JSON config sendiri
)

target_compile_features(my_app PRIVATE cxx_std_17)
```

### 1.3 Header yang Perlu Di-include

Hanya header di `include/runtime-engine/` yang merupakan **API publik stabil**. Jangan meng-include file dari `src/`.

```cpp
// Header utama (facade)
#include "runtime-engine/runtime.hpp"

// Tipe data request & result
#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/generation_handle.hpp"
#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/embedding_result.hpp"
#include "runtime-engine/embedding_identity.hpp"
#include "runtime-engine/batch_generation.hpp"

// Konfigurasi
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/runtime_status.hpp"

// STT/TTS (opsional, jika backend sherpa-onnx aktif)
#include "runtime-engine/stt_types.hpp"
#include "runtime-engine/tts_types.hpp"
```

### 1.4 Opsi Kompilasi Backend

Secara default, backend `llama_cpp` aktif dan `sherpa_onnx` otomatis diaktifkan jika tersedia. Anda bisa mengontrolnya:

```bash
cmake -S . -B build \
  -DRUNTIME_ENGINE_ENABLE_LLAMA_CPP=ON \
  -DRUNTIME_ENGINE_ENABLE_SHERPA_ONNX=ON \
  -DSHERPA_ONNX_ROOT=/path/to/prebuilt/sherpa-onnx
```

---

## 2. Arsitektur & Konsep Kunci

### 2.1 Namespace

```cpp
namespace llamaseed::engine {
    class Runtime;                 // Facade utama
    struct EngineConfig;           // Konfigurasi global
    struct LlmConfig;              // Konfigurasi model chat
    struct EmbeddingConfig;        // Konfigurasi model embedding
    struct GenerationRequest;      // Request inferensi
    struct GenerationResult;       // Hasil inferensi
    class GenerationHandle;        // Handle async
    // ...
}
```

### 2.2 Diagram Arsitektur

```
┌──────────────────────────────────────────────────────────────┐
│                 Aplikasi Anda (Consumer)                     │
│   Runtime::generate() / embed() / transcribe() / ...         │
└────────────────────────────┬─────────────────────────────────┘
                             │
                             ▼
┌──────────────────────────────────────────────────────────────┐
│                   Runtime (Facade/PIMPL)                     │
│   • JobGuard (pelacakan in-flight)                           │
│   • Abort signal registry                                    │
└────────────────────────────┬─────────────────────────────────┘
                             │
        ┌────────────────────┼────────────────────┐
        ▼                    ▼                    ▼
┌──────────────┐   ┌─────────────────┐   ┌──────────────┐
│ ModelResidency│   │ ExecutionControl│   │ BackendReg.  │
│ Gate (kuota) │   │ (antrean slot)  │   │ (provider)   │
└──────────────┘   └─────────────────┘   └──────┬───────┘
                                                │
                       ┌────────────────────────┼──────────────────────┐
                       ▼                        ▼                      ▼
              ┌────────────────┐      ┌────────────────┐     ┌────────────────┐
              │ LlamaBackend   │      │ SherpaBackend  │     │ Backend lain   │
              │ (LLM+Embed)    │      │ (STT+TTS)      │     │ (custom)       │
              └────────────────┘      └────────────────┘     └────────────────┘
```

### 2.3 Prinsip Desain

1. **Satu Instance `Runtime` per Aplikasi** — Dibuat sekali, dipakai bersama. Thread-safe.
2. **Backend-Agnostic** — Aplikasi tidak perlu tahu apakah LLM dijalankan oleh `llama.cpp` atau backend lain.
3. **Konfigurasi 3 File Terpisah** — `runtime.json`, `llm.json`, `embedding.json` (dan opsional `stt.json`/`tts.json`).
4. **Lazy Loading** — Model baru dimuat saat pertama kali diperlukan, kecuali Anda memanggil `preload()`.
5. **Error Handling Eksplisit** — Semua API mengembalikan `Result<T>` dengan `OperationStatus` dan pesan error.

---

## 3. Konfigurasi 3 Lapisan

### 3.1 Ringkasan

| File | Dipakai oleh | Isi |
|------|--------------|-----|
| `runtime.json` | `configure_engine()` | Kebijakan global: antrean, kuota model, backend default |
| `llm.json` | `generate()` | Model chat, template, sampler, konteks |
| `embedding.json` | `embed()` / `embed_batch()` | Model embedding, pooling, normalisasi |
| `stt.json` | `transcribe()` | Model STT (Whisper/transducer/dll) |
| `tts.json` | `synthesize()` | Model TTS (VITS/Kokoro/Matcha) |

### 3.2 `runtime.json` — Konfigurasi Global

```json
{
  "engine": {
    "load_strategy": "lazy",
    "execution_mode": "per_session",
    "max_concurrency": 0,
    "max_queue_size": 0,
    "queue_timeout_ms": 0,
    "max_loaded_models": 0,
    "load_mode": "auto",
    "lazy_mode": "auto",
    "session_cache_path": ".cache/llamaseed/session-cache",
    "default_backends": {
      "llm": "llama_cpp",
      "embedding": "llama_cpp",
      "stt": "sherpa_onnx",
      "tts": "sherpa_onnx"
    },
    "session": {
      "default_session_id": "default",
      "max_active_sessions": 3,
      "idle_timeout_sec": 0,
      "eviction": "lru"
    },
    "backend_plugins_path": "",
    "enable_npu": true,
    "verbose": false
  }
}
```

**Field penting:**

| Field | Nilai | Keterangan |
|-------|-------|------------|
| `execution_mode` | `per_session` / `sequential` / `pooled` | Mode paralelisme global |
| `max_loaded_models` | `0` = tak terbatas, `>0` = kuota keras | Batas model unik di RAM |
| `max_queue_size` | `0` = tak terbatas | Batas antrean request |
| `queue_timeout_ms` | `0` = tunggu selamanya | Timeout antrean |
| `session.eviction` | `lru` / `fifo` / `none` | Kebijakan eviksi sesi |

### 3.3 `llm.json` — Konfigurasi Model Chat

```json
{
  "system_prompt": "Kamu adalah asisten AI yang membantu.",
  "chat_template": "model",
  "thinking_mode": "disabled",
  "reasoning_format": "none",
  "session_id": "chat-1",
  "persistent_cache": false,
  "backend": "auto",
  "pin_in_memory": false,

  "model": {
    "path": "/absolute/path/to/model.gguf"
  },

  "context": {
    "n_ctx": 4096,
    "n_batch": 512,
    "n_threads": 4,
    "flash_attn": "auto",
    "kv_unified": true,
    "n_seq_max": 1
  },

  "sampler": {
    "mode": "standard",
    "temperature": 0.7,
    "top_p": 0.95,
    "top_k": 40,
    "min_p": 0.05,
    "penalty_repeat": 1.1,
    "seed": 42
  },

  "generation": {
    "grace_tokens": 100,
    "max_token_repeat_streak": 8
  }
}
```

**Catatan kritis:**
- `system_prompt`, `chat_template`, `thinking_mode`, `reasoning_format`, `session_id`, `persistent_cache` **wajib di root JSON**, bukan di dalam `model` atau `context`.
- `model.path` wajib diisi; llama.cpp memakai file GGUF, sedangkan `open_rknpu2` menerima direktori model atau file `.rkopen`.
- `sampler.mode`: `standard` | `greedy` | `mirostat_v2` | `dry`.

Untuk backend Rust `open_rknpu2`, tambahkan konfigurasi khusus berikut. Opsi ini hanya
diterapkan oleh backend tersebut; nama dan nilainya terpisah dari opsi `context` llama.cpp.

```json
{
  "backend": "open_rknpu2",
  "model": { "path": "/absolute/path/to/model.rkopen" },
  "open_rknpu2": {
    "context_tokens": 0,
    "prefill_chunk_tokens": 128,
    "prefill_lanes": 1,
    "compute_threads": 4,
    "npu_core_mask": 7,
    "cpu_affinity_mask": 240,
    "autotune_enabled": true,
    "tuning_cache_path": "",
    "attention_tile_tokens": 512
  }
}
```

- `context_tokens: 0` memakai batas konteks model; nilai positif meminta kapasitas tertentu.
- `prefill_chunk_tokens` adalah ukuran chunk prefill Rust, bukan `n_batch` llama.cpp.
- `prefill_lanes` menerima `1` atau `2`; model/arsitektur tertentu dapat membatasi penggunaan dua lane.
- `compute_threads`, `cpu_affinity_mask`, dan `npu_core_mask` mengatur thread serta affinity CPU/NPU.
- `autotune_enabled` mengaktifkan penggunaan tuning runtime. `tuning_cache_path` kosong memakai cache default di sebelah model.
- `attention_tile_tokens` memilih ukuran tile attention; kompatibilitas kombinasi nilainya divalidasi engine Rust.
- Jika parameter load berbeda, runtime membuat instance engine tersendiri. Karena itu, beberapa konfigurasi untuk model yang sama dapat memakai RAM/NPU secara bersamaan.

### 3.4 `embedding.json` — Konfigurasi Model Embedding

```json
{
  "model": {
    "path": "/absolute/path/to/embedding.gguf",
    "n_ctx": 2048,
    "n_batch": 512,
    "n_threads": "auto"
  },
  "embedding": {
    "pooling": "auto",
    "normalize": true,
    "dimensions": 0
  },
  "processing": {
    "batch_size": 16
  }
}
```

**Catatan:**
- `pooling`: `auto` | `mean` | `cls` | `last`. `none` dan `rank` ditolak.
- `dimensions: 0` = pakai dimensi native model. Jika `> 0`, harus sama persis dengan output model.
- Input tidak pernah dipotong diam-diam. Jika token > `n_ctx` atau `n_batch`, API mengembalikan `ErrorTokenLimit`.

---

## 4. Lifecycle & Thread Safety

### 4.1 Pola Inisialisasi Standar

```cpp
#include "runtime-engine/runtime.hpp"
using namespace llamaseed::engine;

int main() {
    // 1. Buat satu instance Runtime untuk seluruh aplikasi
    Runtime runtime;

    // 2. Konfigurasi engine (panggil sekali di awal)
    runtime.configure_engine("config/runtime.json");

    // 3. (Opsional) Preload model agar tidak ada latency saat request pertama
    runtime.preload({"config/llm.json", "config/embedding.json"});

    // 4. Gunakan runtime sepuasnya (thread-safe)
    // ...

    // 5. Shutdown eksplisit (opsional, destructor juga memanggil ini)
    runtime.shutdown();
    return 0;
}
```

### 4.2 Thread Safety

- **Satu instance `Runtime` boleh dipakai dari banyak thread secara bersamaan.**
- Semua operasi API diantrekan secara internal (FIFO per instance).
- **Callback request (`on_token`, `on_reasoning`, dll.) dipanggil di thread worker.** Jangan memanggil API `Runtime` secara sinkron dari dalam callback.

### 4.3 Shutdown Aman

```cpp
runtime.shutdown();  // Idempotent, aman dipanggil berkali-kali
```

Saat `shutdown()` dipanggil:
1. Request baru langsung ditolak dengan `ErrorShutdown`.
2. Seluruh job aktif menerima sinyal abort.
3. Fungsi menunggu semua job selesai sebelum membebaskan resource.
4. Thread yang sedang mengantre dibangunkan dengan `ErrorShutdown`.

---

## 5. API Generasi Teks (LLM)

### 5.1 Generasi Sinkron (Prompt Biasa)

```cpp
GenerationRequest req;
req.prompt = "Jelaskan fotosintesis dalam 2 kalimat.";
req.max_tokens = 256;
req.stop_strings = {"\n\n"};

auto result = runtime.generate("config/llm.json", req);
if (!result.ok()) {
    std::cerr << "Error: " << result.error_message << "\n";
    return 1;
}
std::cout << result.value.text << "\n";
```

### 5.2 Generasi Sinkron dengan `LlmConfig` In-Memory

Tanpa file JSON, Anda bisa menyusun konfigurasi langsung di memori:

```cpp
LlmConfig cfg;
cfg.model.path = "/models/qwen3-0.6b.gguf";
cfg.context.n_ctx = 4096;
cfg.sampler.temperature = 0.7f;
cfg.session_id = "my-session";
cfg.system_prompt = "You are helpful.";

GenerationRequest req;
req.prompt = "Halo";
req.max_tokens = 64;

auto result = runtime.generate(cfg, req);
```

### 5.3 Chat dengan Messages + Streaming

```cpp
GenerationRequest req;
req.session_id = "user-123";
req.messages = {
    {"system", "Kamu adalah asisten yang ringkas."},
    {"user", "Jelaskan RAG dalam 2 kalimat."}
};
req.max_tokens = 256;
req.strip_thinking = true;

// Callback streaming
req.on_token = [](const std::string& piece) {
    std::cout << piece << std::flush;
};
req.on_reasoning = [](const std::string& thought) {
    // Tangani proses <think> secara terpisah (opsional)
};
req.on_prompt_ready = [](size_t prompt_tokens) {
    std::cout << "[prompt: " << prompt_tokens << " tokens]\n";
};

auto result = runtime.generate("config/llm.json", req,
                               /*stream=*/true,
                               /*collect_metrics=*/true);
if (result.ok()) {
    const auto& m = result.value.metrics;
    std::cout << "\n[gen=" << m.gen_tokens
              << " tps=" << m.generation_tps
              << " ttft=" << m.ttft_ms << "ms]\n";
}
```

### 5.4 Generasi Asinkron + Pembatalan

```cpp
GenerationRequest req;
req.prompt = "Tulis esai panjang...";
req.max_tokens = 1024;

// Langsung kembali dengan handle
GenerationHandle handle = runtime.generate_async("config/llm.json", std::move(req));

// Polling non-blocking
while (!handle.is_done()) {
    // Lakukan pekerjaan lain...
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Batalkan jika perlu (mis. user klik "Stop")
    if (user_requested_cancel) {
        handle.cancel();
        break;
    }
}

auto result = handle.get();  // Memblokir sampai selesai
```

### 5.5 Thinking Mode (Reasoning)

Di `llm.json`:
```json
{
  "thinking_mode": "auto",
  "reasoning_format": "none"
}
```

Di request:
```cpp
req.strip_thinking = true;   // Sembunyikan <think>...</think> dari result.text
req.on_reasoning = [](const std::string& piece) {
    // Tampilkan reasoning secara terpisah
    std::cerr << "[thinking] " << piece;
};
```

Hasil:
- `result.value.text` — jawaban akhir (bersih dari `<think>`).
- `result.value.reasoning_text` — seluruh isi blok `<think>`.

### 5.6 Grammar GBNF & Token Ban

```cpp
GenerationRequest req;
req.prompt = "Apakah kamu setuju? Jawab yes atau no.";
req.grammar_gbnf = "root ::= \"yes\" | \"no\"";
req.grammar_root = "root";
req.banned_tokens = {"no"};  // Paksa jawab "yes"
```

---

## 6. API Embedding

### 6.1 Embedding Tunggal

```cpp
auto result = runtime.embed("config/embedding.json",
                            "Teks yang akan di-embed");
if (!result.ok()) {
    std::cerr << result.error_message << "\n";
    return 1;
}

const auto& emb = result.value;
std::cout << "Dimensi: " << emb.dimension << "\n";
std::cout << "Identitas: " << emb.identity.to_string() << "\n";
// emb.values → std::vector<float>
```

### 6.2 Embedding dengan Template Preprocessing

```cpp
EmbeddingRequest item;
item.text = "Isi dokumen";
item.prompt = "passage: {text}";
item.variables["language"] = "id";

auto result = runtime.embed("config/embedding.json", item);
// Teks yang di-embed: "passage: Isi dokumen"
```

### 6.3 Batch Embedding

```cpp
BatchEmbeddingRequest batch;
batch.requests = {
    {"dokumen pertama", "", {}},
    {"dokumen kedua", "passage: {text}", {}},
};

auto result = runtime.embed_batch("config/embedding.json", batch);
if (!result.ok()) {
    std::cerr << "Batch error: " << result.error_message << "\n";
    return 1;
}

for (const auto& item : result.value.items) {
    if (item.ok()) {
        std::cout << "[" << item.input_index << "] dim="
                  << item.embedding.dimension << "\n";
    } else {
        std::cerr << "[" << item.input_index << "] gagal: "
                  << item.error_message << "\n";
    }
}
std::cout << "Sukses: " << result.value.successful_count()
          << ", Gagal: " << result.value.failed_count() << "\n";
```

### 6.4 Validasi Identitas Embedding

Sebelum mencampur vektor dari sumber berbeda di indeks yang sama:

```cpp
auto emb1 = runtime.embed("config/embedding_a.json", "teks");
auto emb2 = runtime.embed("config/embedding_b.json", "teks");

if (emb1.value.identity.compatible_with(emb2.value.identity)) {
    // Aman dicampur di indeks yang sama
} else {
    // Model/preprocessing berbeda → jangan dicampur!
}
```

---

## 7. Batch Generation (Hybrid)

### 7.1 Konsep Hybrid

`generate_batch()` menggabungkan dua mode secara otomatis:

- **Mode A (Multi-Context)** — Tiap item dengan config/model berbeda dapat sesi sendiri.
- **Mode B (Multi-Sequence / Continuous Batching)** — Item stateless dengan signature Model+Context identik digabung ke satu `ExecutionContext` dengan `seq_id` terpisah.

### 7.2 Contoh Penggunaan

```cpp
BatchGenerationRequest batch;
batch.auto_multi_sequence = true;     // Default: true
batch.default_max_seq_per_context = 4;
batch.fail_fast = false;              // Error satu item tidak batalkan yang lain

// Item 1 & 2: model & context sama → akan digabung ke 1 grup multi-seq
BatchGenerationItem item1;
item1.llm_config = cfg_a;
item1.request.messages = {{"user", "Ibu kota Jepang?"}};
item1.request.max_tokens = 32;
batch.items.push_back(std::move(item1));

BatchGenerationItem item2;
item2.llm_config = cfg_a;
item2.llm_config.system_prompt = "Kamu adalah penyair.";
item2.request.messages = {{"user", "Satu baris pantun hujan"}};
item2.request.max_tokens = 32;
batch.items.push_back(std::move(item2));

// Item 3: model berbeda → grup sendiri
BatchGenerationItem item3;
item3.config_path = "config/llm_kreatif.json";
item3.request.prompt = "Ringkas konsep MVCC SQLite.";
item3.request.max_tokens = 128;
batch.items.push_back(std::move(item3));

auto result = runtime.generate_batch(batch, /*stream=*/false, /*collect_metrics=*/true);

for (const auto& item : result.value.items) {
    if (item.ok()) {
        std::cout << "[" << item.input_index << "] " << item.generation.text << "\n";
    } else {
        std::cerr << "[" << item.input_index << "] ERROR: " << item.error_message << "\n";
    }
}

std::cout << "Grup eksekusi: " << result.value.execution_groups_count << "\n";
std::cout << "Grup multi-seq: " << result.value.multi_seq_groups_count << "\n";
```

### 7.3 Batch Async + Cancel

```cpp
auto handle = runtime.generate_batch_async(std::move(batch));

// Batalkan seluruh batch
handle.cancel();

auto result = handle.get();
```

### 7.4 Item Stateful Tidak Digabung

Item dengan karakteristik berikut **selalu dapat grup sendiri** (KV-cache terpisah):
- `reset_generate = false`
- `anchor_turn > 0`
- `persistent_cache = true`

---

## 8. API Speech (STT & TTS)

### 8.1 Speech-to-Text (STT)

```cpp
SttRequest req;
req.audio.samples = pcm_float_mono_16khz;  // std::vector<float>
req.audio.sample_rate = 16000;
req.language_override = "id";

// Opsi 1: dari buffer PCM
auto result = runtime.transcribe("config/stt.json", req);

// Opsi 2: dari file WAV
SttRequest req2;
req2.wav_path = "/path/to/audio.wav";
auto result2 = runtime.transcribe("config/stt.json", req2);

if (result.ok()) {
    std::cout << "Teks: " << result.value.text << "\n";
    std::cout << "Bahasa: " << result.value.detected_language << "\n";
    for (const auto& seg : result.value.segments) {
        std::cout << "[" << seg.start_sec << "s - " << seg.end_sec << "s] "
                  << seg.text << "\n";
    }
}
```

**STT Async:**
```cpp
auto handle = runtime.transcribe_async("config/stt.json", std::move(req));
handle.cancel();  // jika perlu
auto result = handle.get();
```

### 8.2 Text-to-Speech (TTS)

```cpp
TtsRequest req;
req.text = "Halo, selamat datang di aplikasi kami.";
req.speaker_id = 0;
req.speed = 1.0f;

// Streaming audio per kalimat
req.on_audio_chunk = [](const float* samples, size_t count, int32_t sample_rate) {
    // samples: PCM float mono, count: jumlah sample, sample_rate: Hz
    play_audio(samples, count, sample_rate);
};

auto result = runtime.synthesize("config/tts.json", req, /*stream=*/true);
if (result.ok()) {
    std::cout << "Durasi: " << result.value.audio.duration_sec() << "s\n";
    std::cout << "RTF: " << result.value.rtf << "\n";  // < 1.0 = lebih cepat dari real-time
}
```

---

## 9. Manajemen Sesi & KV-Cache

### 9.1 Resolusi `session_id`

Urutan prioritas:
1. `request.session_id`
2. `llm_config.session_id`
3. `engine.session.default_session_id` (dari `runtime.json`)
4. `"default"`

### 9.2 Kontrol KV-Cache per Request

| Kombinasi | Perilaku |
|-----------|----------|
| `reset_generate=true`, `anchor_turn=0` | Hapus seluruh KV, prefill dari nol |
| `reset_generate=true`, `anchor_turn=N>0` | Pertahankan prefix sebelum user turn ke-N (wajib `messages`) |
| `reset_generate=false`, `anchor_turn=0` | Reuse KV penuh (multi-turn conversation) |

**Contoh multi-turn dengan KV reuse:**

```cpp
// Turn 1
GenerationRequest r1;
r1.session_id = "chat-1";
r1.messages = {{"user", "Nama saya Budi."}};
r1.max_tokens = 64;
r1.reset_generate = true;   // Bersihkan dari nol
r1.anchor_turn = 0;
runtime.generate("config/llm.json", r1);

// Turn 2 — KV dari turn 1 otomatis di-reuse (common prefix)
GenerationRequest r2;
r2.session_id = "chat-1";
r2.messages = {
    {"user", "Nama saya Budi."},
    {"assistant", "Halo Budi!"},
    {"user", "Siapa nama saya?"}
};
r2.max_tokens = 32;
r2.reset_generate = false;  // Reuse KV penuh
r2.anchor_turn = 0;
auto result = runtime.generate("config/llm.json", r2);
// result.value.text → "Nama Anda Budi."
```

### 9.3 Persistent KV-Cache (`.llmcache`)

Aktifkan di `llm.json`:
```json
{
  "session_id": "chat-1",
  "persistent_cache": true,
  "model": { "path": "/models/chat.gguf" }
}
```

Di `runtime.json`, atur direktori cache:
```json
{
  "engine": {
    "session_cache_path": ".cache/llamaseed/session-cache"
  }
}
```

Di request:
```cpp
req.reset_generate = true;
req.anchor_turn = 1;  // Simpan system prompt ke cache
req.messages = {{"user", "Halo"}};
```

**Syarat persistent cache:**
- `persistent_cache: true` di config
- `reset_generate: true`
- `anchor_turn > 0`
- `messages` tidak kosong

Cache divalidasi terhadap model file, context size, dan prefix token. Cache yang tidak cocok otomatis dibangun ulang.

### 9.4 Reset Sesi Eksplisit

```cpp
runtime.reset_session("config/llm.json", "chat-1");  // Reset satu sesi
runtime.reset_session("chat-1");                     // Reset semua sesi dengan ID ini
runtime.reset_all_sessions("config/llm.json");       // Reset semua sesi dari config ini
```

---

## 10. Error Handling & Status Codes

### 10.1 Memeriksa Hasil

```cpp
auto result = runtime.generate("config/llm.json", req);

if (!result.ok()) {
    std::cerr << "Status: " << operation_status_name(result.status) << "\n";
    std::cerr << "Pesan: " << result.error_message << "\n";
    return 1;
}

if (!result.value.success) {
    // Generasi selesai tapi gagal (mis. context limit)
    std::cerr << "Finish reason: " << finish_reason_name(result.value.finish_reason) << "\n";
}
```

### 10.2 Daftar Status Code

| Status | Keterangan |
|--------|------------|
| `Success` | Operasi berhasil |
| `ErrorInvalidConfig` | Konfigurasi/request tidak valid |
| `ErrorModelNotFound` | File model tidak ada |
| `ErrorModelLoadFailed` | Gagal memuat model |
| `ErrorContextCreateFailed` | Gagal membuat context |
| `ErrorNotReady` | Runtime/sesi belum siap |
| `ErrorShutdown` | Runtime sudah di-shutdown |
| `ErrorTokenLimit` | Token melebihi `n_ctx`/`n_batch` |
| `ErrorEmbeddingNotSupported` | Model tidak mendukung embedding |
| `ErrorBusy` | Antrean penuh / kuota model penuh |
| `ErrorTimeout` | Timeout menunggu giliran |
| `ErrorBackendNotAvailable` | Backend tidak terkompilasi |
| `ErrorUnsupportedModality` | Backend tidak mendukung modality ini |
| `ErrorInvalidInput` | Input audio/teks tidak valid |
| `ErrorInternal` | Error internal tak terduga |

### 10.3 Finish Reason (Generasi)

| Reason | Keterangan |
|--------|------------|
| `EOG` (stop) | Model selesai secara alami (token EOS) |
| `Length` | Mencapai `max_tokens` |
| `StopString` | Menemukan `stop_strings` |
| `ContextLimit` | KV cache penuh |
| `Cancelled` | Dibatalkan oleh user/abort signal |

---

## 11. Pola Umum & Best Practices

### 11.1 Aplikasi Chat Multi-User

```cpp
class ChatServer {
    Runtime runtime_;  // Satu instance untuk seluruh server
public:
    ChatServer() {
        runtime_.configure_engine("config/runtime.json");
    }

    std::string handle_user_message(const std::string& user_id,
                                    const std::string& message) {
        GenerationRequest req;
        req.session_id = "user-" + user_id;  // Sesi per user
        req.messages = load_conversation(user_id);
        req.messages.push_back({"user", message});
        req.max_tokens = 512;
        req.reset_generate = false;  // Reuse KV antar turn
        req.anchor_turn = 0;

        auto result = runtime_.generate("config/llm.json", req);
        if (!result.ok()) throw std::runtime_error(result.error_message);

        save_conversation(user_id, req.messages, result.value.text);
        return result.value.text;
    }
};
```

### 11.2 RAG Pipeline (Embed + Search + Generate)

```cpp
// 1. Embed dokumen
auto doc_emb = runtime.embed("config/embedding.json", document_text);
if (!doc_emb.ok()) { /* handle error */ }

// 2. Simpan ke vector store dengan identity sebagai space_id
vector_store.upsert(doc_id, doc_emb.value.values,
                    doc_emb.value.identity.to_string());

// 3. Embed query
auto q_emb = runtime.embed("config/embedding.json", user_query);

// 4. Search
auto hits = vector_store.search(q_emb.value.values, /*top_k=*/5);

// 5. Validasi identitas (jangan campur vektor beda model!)
for (const auto& hit : hits) {
    if (!q_emb.value.identity.compatible_with(hit.identity)) {
        // Skip atau rebuild indeks
    }
}

// 6. Generate dengan konteks
GenerationRequest req;
req.messages = {
    {"system", "Jawab berdasarkan konteks berikut:\n" + build_context(hits)},
    {"user", user_query}
};
auto answer = runtime.generate("config/llm.json", req);
```

### 11.3 Aplikasi dengan Kuota Model Ketat

```cpp
// runtime.json
{
  "engine": {
    "max_loaded_models": 2,
    "queue_timeout_ms": 5000
  }
}

// Pin model utama agar tidak pernah di-evict
// Di llm.json:
{
  "pin_in_memory": true,
  "model": { "path": "/models/utama.gguf" }
}

// Lepas pin saat perlu memuat model lain
runtime.unpin_model("/models/utama.gguf");
```

### 11.4 Streaming ke UI dengan Cancellation

```cpp
std::atomic<bool> user_cancelled{false};

GenerationRequest req;
req.messages = {{"user", user_input}};
req.max_tokens = 1024;
req.abort_signal = std::make_shared<std::atomic<bool>>(false);

req.on_token = [&](const std::string& piece) {
    ui_append_text(piece);
    if (user_cancelled.load()) {
        req.abort_signal->store(true);
    }
};

auto handle = runtime.generate_async("config/llm.json", std::move(req));

// Di thread UI, saat user klik "Stop":
stop_button.on_click = [&]() {
    user_cancelled.store(true);
    handle.cancel();
};

auto result = handle.get();
```

### 11.5 Preloading Model di Startup

```cpp
int main() {
    Runtime runtime;
    runtime.configure_engine("config/runtime.json");

    // Muat semua model yang akan dipakai agar request pertama cepat
    runtime.preload({
        "config/llm_chat.json",
        "config/llm_writer.json",
        "config/embedding.json"
    });

    // Jalankan aplikasi...
    run_app(runtime);
    return 0;
}
```

---

## 12. Troubleshooting

### 12.1 Model Tidak Ditemukan

**Gejala:** `ErrorModelNotFound`

**Penyebab:**
- `model.path` di JSON bukan absolute path.
- File tidak ada atau bukan file reguler.

**Solusi:**
```cpp
// Pastikan path absolute dan file ada
#include <filesystem>
if (!std::filesystem::is_regular_file(cfg.model.path)) {
    throw std::runtime_error("Model file tidak ada: " + cfg.model.path);
}
```

### 12.2 Antrean Penuh / Timeout

**Gejala:** `ErrorBusy` atau `ErrorTimeout`

**Penyebab:**
- `max_queue_size` terlampaui.
- `queue_timeout_ms` habis karena model sedang dimuat.

**Solusi:**
- Naikkan `max_queue_size` atau set `0` (tak terbatas).
- Naikkan `queue_timeout_ms`.
- Panggil `preload()` di startup untuk menghindari latency load model.
- Periksa `max_loaded_models` — jika terlalu kecil, request akan mengantre.

### 12.3 Token Melebihi Batas

**Gejala:** `ErrorTokenLimit`

**Penyebab:**
- Prompt terlalu panjang untuk `n_ctx`.
- Embedding input > `n_batch`.

**Solusi:**
- Naikkan `context.n_ctx` di `llm.json`.
- Potong prompt secara eksplisit sebelum dikirim.
- Untuk embedding, pastikan `n_batch` cukup untuk input terpanjang.

### 12.4 Backend Tidak Tersedia

**Gejala:** `ErrorBackendNotAvailable` saat memanggil `transcribe()` atau `synthesize()`

**Penyebab:** `sherpa-onnx` tidak terkompilasi.

**Solusi:**
```bash
cmake -S . -B build -DRUNTIME_ENGINE_ENABLE_SHERPA_ONNX=ON \
  -DSHERPA_ONNX_ROOT=/path/to/sherpa-onnx
```

### 12.5 Crash saat Shutdown dengan Async Handle Aktif

**Gejala:** Use-after-free atau hang saat `Runtime` dihancurkan.

**Penyebab:** `GenerationHandle` masih hidup saat `Runtime` di-destroy.

**Solusi:**
```cpp
// Pastikan semua handle selesai sebelum Runtime mati
{
    Runtime runtime;
    auto handle = runtime.generate_async(cfg, req);
    auto result = handle.get();  // Tunggu selesai
}  // Runtime aman di-destroy di sini
```

### 12.6 Embedding Dimensi Tidak Cocok

**Gejala:** `ErrorInvalidConfig` dengan pesan "dimensions mismatch"

**Penyebab:** `embedding.dimensions` di JSON ≠ dimensi native model.

**Solusi:**
- Set `dimensions: 0` untuk pakai dimensi native.
- Atau set ke nilai yang **sama persis** dengan output model.
- Runtime **tidak** melakukan reduksi dimensi implisit.

### 12.7 Persistent Cache Tidak Pernah Hit

**Penyebab umum:**
- Metadata berubah (model file, `system_prompt`, `chat_template`, `type_k`/`type_v`).
- Prefix token tidak cocok (template chat merender prefix berbeda).

**Solusi:**
- Pastikan `anchor_turn` konsisten antar request.
- Jangan ubah `system_prompt` di tengah sesi jika ingin cache hit.
- Periksa log verbose untuk alasan cache miss.

---

## Ringkasan Cepat

```cpp
// Boilerplate minimal
#include "runtime-engine/runtime.hpp"
using namespace llamaseed::engine;

int main() {
    Runtime rt;
    rt.configure_engine("config/runtime.json");

    // LLM
    GenerationRequest req;
    req.messages = {{"user", "Halo"}};
    req.max_tokens = 128;
    if (auto r = rt.generate("config/llm.json", req); r.ok()) {
        std::cout << r.value.text << "\n";
    }

    // Embedding
    if (auto e = rt.embed("config/embedding.json", "teks"); e.ok()) {
        std::cout << "Dimensi: " << e.value.dimension << "\n";
    }

    rt.shutdown();
    return 0;
}
```

---

## Referensi Lebih Lanjut

- **CONFIGURATION.md** — Detail setiap field JSON dan validasinya.
- **USAGE.md** — Contoh penggunaan API yang lebih ringkas.
- **tests/test_usage.cpp** — Contoh end-to-end yang bisa dijalankan.
- **tests/test_fixes.cpp** — Unit test untuk perilaku edge case.
- **docs/runtime-engine.md** — Dokumentasi arsitektur internal (untuk kontributor).

---

Dokumen ini mencakup seluruh API publik `runtime-engine` dari perspektif consumer. Untuk pertanyaan spesifik atau bug, silakan merujuk ke test suite atau dokumentasi arsitektur internal.
