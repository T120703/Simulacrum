Berikut **ROADMAP terkendali** untuk pembangunan **`modules/machina`** (`Simulacrum::Machina`). Dokumen ini bisa langsung disimpan sebagai `modules/machina/ROADMAP.md` untuk mengawal progres, *verification gate*, dan invarian arsitektur di setiap fase.

---

# ROADMAP — Modul `machina` (`Simulacrum::Machina`)

**Tujuan Arsitektur:**
Membangun mesin inferensi AI lokal multi-modalitas & multi-backend berbasis **1 API eksekusi terpadu (`generate`)**, berpola **event-driven**, dengan **Dependency Inversion** (backend tunduk pada kontrak lingkungan) dan **isolasi konfigurasi per backend (`backends.<nama>`)**.

---

## Ringkasan Progres

| Fase | Ruang Lingkup | Status | Gate Utama |
| :--- | :--- | :---: | :--- |
| **Fase 0** | Audit `runtime-engine` & Desain Arsitektur `machina` | ✅ Selesai | Daftar bug P0–P3 & kontrak API disetujui |
| **Fase 1** | 8 Header Publik (`include/machina/`) + Config Loader | ✅ Selesai | Kompilasi `-Werror` + smoke test JSON |
| **Fase 2** | Lapisan Primitive (`src/primitive/`) | ✅ Selesai | Kompilasi `-Werror` + smoke test middleware & pool |
| **Fase 3** | Lapisan Orchestra (`src/orchestra/`) | ✅ Selesai | Kompilasi `-Werror` + smoke test `MockDriver` |
| **Fase 4** | `CMakeLists.txt` + Unit Test Permanen (Zero-Backend) | ✅ Selesai | `ctest` hijau dengan semua backend `OFF` |
| **Fase 5A** | Thin Adapter `open_rknpu2` | ✅ Selesai | Build NPU-only + smoke test NPU |
| **Fase 5B** | Thin Adapter `sherpa_onnx` (STT + TTS) | ⏳ Terjadwal | Build Audio-only + tes kontrak STT/TTS |
| **Fase 5C** | Thin Adapter `llama_cpp` (LLM + Embedding) | ⏳ Terjadwal | Build LLM/Emb + tes KV/cache/multi-seq |
| **Fase 6** | Integrasi Root, Contoh Config, Docs, & Sanitizer | ⏳ Terjadwal | Build matrix + TSan/ASan bersih |

---

## Rincian Per Fase & Gate Verifikasi

### Fase 1 — Kontrak Publik & Config Loader ✅
* **Deliverables:**
  * `include/machina/{status,options,async_handle,types,config,event,request,machina}.hpp`
  * `src/primitive/file_utils.hpp`, `src/primitive/config_loader.cpp`
* **Status:** Terverifikasi kompilasi C++17 `-Wall -Wextra -Wpedantic -Werror` + smoke test.

### Fase 2 — Lapisan Primitive (Environment Core) ✅
* **Deliverables:**
  * `src/primitive/driver_spi.hpp` (`IBackendDriver`, `IModelInstance`, `IEventSink`)
  * `src/primitive/model_pool.hpp` (`ModelPool`, `ModelLease`, atomic `last_used_ns`, LRU embedding cache)
  * `src/primitive/stream_buffer.hpp` (earliest stop-string + UTF-8 safe)
  * `src/primitive/prompt_cache.{hpp,cpp}` (kontainer `.llmcache` via `nlohmann_json`)
  * `src/primitive/event_pipeline.{hpp,cpp}` (Event Middleware untuk LLM, Embedding, STT, TTS)
* **Bug audit yang tertutup:** P0 #2, P0 #3, P1 #6, P1 #8 *(sisi lingkungan)*.
* **Status:** Terverifikasi kompilasi `-Werror` + smoke test.

### Fase 3 — Lapisan Orchestra (Global Coordinator) ✅
* **Deliverables:**
  * `src/orchestra/driver_registry.{hpp,cpp}` (lazy backend init + isolasi `OptionView`)
  * `src/orchestra/execution_controller.hpp` (`PerSession`/`Sequential`/`Pooled`, queue, timeout)
  * `src/orchestra/model_residency_gate.hpp` (`max_loaded_models`, `pin_in_memory`, anti-deadlock)
  * `src/orchestra/machina_impl.{hpp,cpp}`, `src/orchestra/machina.cpp`
* **Bug audit yang tertutup:** P0 #1, P0 #4, P1 #5, P1 #9, P2 #10, P2 #12, P2 #14.
* **Verification Gate 3:**
  * [x] Semua file `src/orchestra/*.cpp` lolos `-Wall -Wextra -Wpedantic -Werror` tanpa satu pun backend diaktifkan.
  * [x] Smoke test dengan `MockBackendDriver` lulus untuk: `generate`, `generate_async` + `cancel()`, `generate_batch` (native batch + fallback), `batch_pool` coalescing + cancel per-item, `ModelResidencyGate` + `pin_in_memory`/`unpin_model`, `ExecutionController` shutdown wakeup, `subscribe`/`unsubscribe`, dan `shutdown()` saat pool aktif.

### Fase 4 — Build System (`CMakeLists.txt`) & Test Suite Inti ✅
* **Deliverables:**
  * `modules/machina/CMakeLists.txt`:
    * Target `machina` + alias `Simulacrum::Machina`.
    * Opsi independen: `MACHINA_ENABLE_LLAMA_CPP`, `MACHINA_ENABLE_OPEN_RKNPU2`, `MACHINA_ENABLE_SHERPA_ONNX`, `MACHINA_BUILD_TESTS`.
    * Link & include SDK **100% kondisional** di dalam blok masing-masing backend (menutup **P2 #11**).
  * `modules/machina/tests/test_machina_core.cpp`: unit test permanen berbasis `MockBackendDriver` yang menggantikan scratch harness Tahap 1–3.
* **Verification Gate 4:**
  * [x] Zero-backend configure/build dan `ctest --output-on-failure` lulus (1/1).
  * [x] `ldd` pada `machina-core-tests` tidak menunjukkan dependensi backend (`llama`, `rknpu2`, `sherpa-onnx`, `onnxruntime`).
  * [x] ASan+UBSan dan TSan build serta CTest lulus (1/1 masing-masing).
  * [x] `git diff --check -- modules/machina` bersih.

### Fase 5 — Thin Backend Adapters (`src/backends/`) ⏳
Dikerjakan berurutan dari adapter paling tipis ke paling kompleks agar setiap integrasi SDK terisolasi:

#### Fase 5A — Adapter `open_rknpu2` (LLM NPU) ✅
* **Deliverables:**
  * `src/backends/open_rknpu2/open_rknpu2_driver.{hpp,cpp}`
  * Membaca hanya `backends["open_rknpu2"]` (`prefill_chunk_tokens`, `prefill_lanes`, `npu_core_mask`, `cpu_affinity_mask`, `autotune_enabled`, `tuning_cache_path`, `attention_tile_tokens`).
  * `validate_model_options()` memvalidasi range opsi NPU sebelum load.
  * Mengirim raw piece langsung ke `IEventSink` (otomatis mendapat `system_prompt`, `<think>`, `StreamBuffer`, `GenerateMetrics`, `canonical_model_key` eviction dari Primitive).
  * `tests/test_machina_open_rknpu2_smoke.cpp`.
* **Verification Gate 5A:**
  * [x] Build sukses dengan `MACHINA_ENABLE_OPEN_RKNPU2=ON` dan `MACHINA_ENABLE_LLAMA_CPP=OFF`.
  * [x] Tes validasi opsi + smoke test NPU; inferensi nyata dengan model Qwen3-4B `.rkopen` menghasilkan teks.

#### Fase 5B — Adapter `sherpa_onnx` (STT & TTS)
* **Deliverables:**
  * `src/backends/sherpa_onnx/sherpa_driver.{hpp,cpp}` (atau dipisah `sherpa_stt_instance.{hpp,cpp}` & `sherpa_tts_instance.{hpp,cpp}` + `sherpa_driver.{hpp,cpp}`).
  * Membaca hanya `backends["sherpa_onnx"]` (`model_type`, `encoder_path`, `decoder_path`, `joiner_path`, `tokens_path`, `vad_model_path`, `lexicon_path`, `data_dir`, `voices_path`, `vocoder_path`, `noise_scale`, `noise_scale_w`, `length_scale`, `provider`).
  * Tidak lagi menyimpan session map / hot-reload / `UseGuard` sendiri (semua dipegang `ModelPool`).
  * STT memancarkan `EventKind::Segment` & `TextDelta`; TTS memancarkan `EventKind::AudioChunk` dan berhenti instan saat `sink.emit()` mengembalikan `false`.
* **Verification Gate 5B:**
  * [ ] Build sukses dengan `MACHINA_ENABLE_SHERPA_ONNX=ON` dan backend lain `OFF`.
  * [ ] Tes validasi opsi STT/TTS + tes kontrak input kosong/model tidak ditemukan (serta smoke test WAV/TTS opsional bila model tersedia).

#### Fase 5C — Adapter `llama_cpp` (LLM & Embedding)
* **Prasyarat:** Memeriksa implementasi `model_manager.{hpp,cpp}` dan `tokenizer.{hpp,cpp}` yang ada di repositori induk (belum termasuk di pack sebelumnya) agar di-port bersih ke `src/backends/llama_cpp/`.
* **Deliverables:**
  * `src/backends/llama_cpp/`:
    * `llama_backend_lifecycle.{hpp,cpp}` (reference-counted `llama_backend_init`/`free`, membaca global `backends["llama_cpp"]`: `plugins_path`, `load_mode`, `lazy_mode`, `enable_npu`).
    * `llama_model_store.{hpp,cpp}` & `llama_tokenizer.{hpp,cpp}` (fix **P1 #7**: teruskan `n_gpu_layers` & `main_gpu`!).
    * `llama_context.{hpp,cpp}` (fix **P2 #13**: perbaiki guard `decode_embedding_batch` terhadap `n_batch`).
    * `llama_llm_instance.{hpp,cpp}` (single + KV session + `.llmcache` via `PromptCache` + `execute_batch` continuous multi-sequence).
    * `llama_embedding_instance.{hpp,cpp}` (single + `execute_batch` multi-sequence micro-batching; cache LRU & L2 norm sudah otomatis ditangani Primitive).
    * `llama_driver.{hpp,cpp}` (membaca hanya `backends["llama_cpp"]` & `validate_model_options()`).
  * `tests/test_machina_llama.cpp`.
* **Verification Gate 5C:**
  * [ ] Build sukses dengan `MACHINA_ENABLE_LLAMA_CPP=ON`.
  * [ ] Lulus tes LLM (sync, async, streaming `<think>`, stop-string, KV session + `anchor_turn`, `.llmcache`, continuous batching) dan Embedding (single, batch, LRU cache hit, `EmbeddingIdentity`).

### Fase 6 — Integrasi, Contoh Konfigurasi, & Hardening ⏳
* **Deliverables:**
  * Contoh konfigurasi JSON standar di `modules/machina/examples/config/` (`machina.json`, `llm.json`, `embedding.json`, `stt.json`, `tts.json`).
  * Dokumentasi `modules/machina/README.md` & panduan singkat penambahan backend baru (`docs/backend_guide.md`).
  * Integrasi opsional ke root `CMakeLists.txt` (tanpa menghapus `runtime-engine` sampai caller selesai migrasi).
* **Verification Gate 6 (Final):**
  * [ ] Matrix build lulus: `ALL=OFF`, `OPEN_RKNPU2=ON`, `SHERPA=ON`, `LLAMA=ON`, `ALL=ON`.
  * [ ] `ctest --output-on-failure` 100% lulus.
  * [ ] Uji konkuren dengan AddressSanitizer / ThreadSanitizer (`-fsanitize=address,undefined` dan `-fsanitize=thread`) bersih tanpa data race pada `test_machina_core`.

---

## Invarian Arsitektur (Aturan Kendali)
Agar arah modul tidak melenceng kembali selama pengerjaan Fase 3–6:
1. **Arah dependensi satu jalur:** `backends/*` → `primitive/*` ← `orchestra/*`. File di `include/machina/`, `src/primitive/`, dan `src/orchestra/` **dilarang** meng-include header SDK backend apa pun (`llama.h`, `open_rknpu2_c.h`, `sherpa-onnx`).
2. **Isolasi konfigurasi backend:** Setiap backend hanya boleh membaca `config.backend_options("<nama_backend>")` dan `env.backend_options("<nama_backend>")`. Tidak boleh menambah field spesifik backend ke struct publik `ModelConfig` atau `MachinaConfig`.
3. **Single source of truth untuk fitur umum:** `<think>` parsing, `StreamBuffer`, `system_prompt` prep, `GenerateMetrics`, LRU embedding cache, L2 normalization, `ModelPool` residency/eviction, dan `canonical_model_key` **hanya** berada di `src/primitive/`—tidak boleh diduplikasi di dalam adapter backend.
4. **Gate wajib sebelum pindah fase:** Kompilasi `-Wall -Wextra -Wpedantic -Werror` + `git diff --check` + tes fase berjalan hijau sebelum melanjut ke fase berikutnya.

---

Fase 3, Fase 4, dan Fase 5A telah diverifikasi. Inferensi nyata Fase 5A memakai `Qwen3-4B-W4A8-Mixed-QQQ-Rot-RK3588.rkopen` berhasil. Langkah berikutnya adalah **Fase 5B (`sherpa_onnx`)**.
