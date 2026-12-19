#include "runtime-engine/runtime.hpp"
#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/runtime_config.hpp"

// Header internal dari src/ untuk unit test terisolasi
#include "generation/stream_buffer.hpp"
#include "generation/session_manager.hpp"
#include "core/execution_controller.hpp"
#include "core/model_residency_gate.hpp"
#include "core/backend_registry.hpp"
#include "core/backend_interface.hpp"
#include "backend/backend_manager.hpp"
#include "cache/prompt_cache_manager.hpp"
#include "config/json_parser.hpp"
#include "utils/file_utils.hpp"

#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace simulacrum::engine;

void require(bool condition, const std::string& msg) {
    if (!condition) {
        throw std::runtime_error("TEST GAGAL: " + msg);
    }
}

// ============================================================================
// 1. Uji Perbaikan EmbeddingRequest::render() (Multi-placeholder & Anti-Injeksi)
// ============================================================================
void test_embedding_render() {
    std::cout << "[1/8] Menguji EmbeddingRequest::render()...\n";

    EmbeddingRequest req;
    req.text = "nilai {lang} dan {text}";
    req.prompt = "[{lang}] Input1: {text} | Input2: {text} | Lang2: {lang} | Unknown: {none}";
    req.variables["lang"] = "id_{text}";

    const std::string rendered = req.render();
    const std::string expected =
        "[id_{text}] Input1: nilai {lang} dan {text} | Input2: nilai {lang} dan {text} | Lang2: id_{text} | Unknown: {none}";

    require(rendered == expected,
            "Render mismatch.\n  Didapat : " + rendered + "\n  Harapan : " + expected);
}

// ============================================================================
// 2. Uji StreamBuffer: Earliest Stop-String & UTF-8 Multibyte Boundary
// ============================================================================
void test_stream_buffer() {
    std::cout << "[2/8] Menguji StreamBuffer (Earliest Stop & UTF-8 Boundary)...\n";

    // A. Pemilihan stop string terawal (bukan urutan pertama di vector)
    {
        std::string streamed;
        std::string full_output;
        std::string matched_stop;

        StreamBuffer buf({"STOP_AKHIR", "STOP_AWAL"}, [&](const std::string& piece) {
            streamed += piece;
        });

        bool stopped = buf.process_piece("Awal teks STOP_AWAL tengah STOP_AKHIR", full_output, matched_stop);
        require(stopped, "Seharusnya mendeteksi stop string");
        require(matched_stop == "STOP_AWAL", "Harus memilih STOP_AWAL (posisi paling awal), bukan: " + matched_stop);
        require(full_output == "Awal teks ", "Output salah: " + full_output);
        require(streamed == "Awal teks ", "Streamed salah: " + streamed);
    }

    // B. Pemecahan UTF-8 multibyte & tumpang tindih byte dengan prefix stop string
    {
        std::vector<std::string> emitted_chunks;
        std::string full_output;
        std::string matched_stop;

        // Karakter Euro '€' = 3 byte UTF-8: \xE2 \x82 \xAC
        // Stop string sengaja diawali byte lanjutan '\x82\xAC' untuk menguji clamping
        StreamBuffer buf({"\x82\xAC"}, [&](const std::string& piece) {
            emitted_chunks.push_back(piece);
        });

        // Kirim karakter 'A' + lead byte '\xE2' + byte '\x82' (parsial stop string)
        bool stopped = buf.process_piece("A\xE2\x82", full_output, matched_stop);
        require(!stopped, "Belum boleh berhenti");
        // Hanya "A" yang boleh dipancarkan; "\xE2" harus ditahan karena UTF-8 belum lengkap
        require(full_output == "A", "Byte UTF-8 parsial bocor ke output: " + full_output);

        // Kirim sisa karakter yang tidak jadi stop string
        stopped = buf.process_piece("Z", full_output, matched_stop);
        buf.flush_remaining();
        require(!stopped, "Tidak ada stop string");
        require(full_output == "A\xE2\x82Z", "Buffer flush gagal");
    }

    // C. Emoji 4-byte terbelah di antara 2 token lalu diikuti stop string terbelah
    {
        std::string streamed;
        std::string full_output;
        std::string matched_stop;

        StreamBuffer buf({"</end>"}, [&](const std::string& piece) {
            streamed += piece;
        });

        // Emoji 🚀 = \xF0\x9F\x9A\x80
        require(!buf.process_piece("Hi \xF0\x9F", full_output, matched_stop), "Token 1 belum stop");
        require(streamed == "Hi ", "Lead emoji tidak boleh bocor sebelum lengkap");

        require(!buf.process_piece("\x9A\x80</e", full_output, matched_stop), "Token 2 belum stop");
        require(streamed == "Hi \xF0\x9F\x9A\x80", "Emoji lengkap harus langsung dipancarkan");

        require(buf.process_piece("nd>sisa", full_output, matched_stop), "Token 3 harus trigger stop");
        require(matched_stop == "</end>", "Stop string harus cocok");
        require(full_output == "Hi \xF0\x9F\x9A\x80", "Sisa setelah stop string tidak boleh masuk");
    }
}

// ============================================================================
// 3. Uji ExecutionController: Shutdown Membangunkan Antrean Thread
// ============================================================================
void test_execution_controller_shutdown() {
    std::cout << "[3/8] Menguji ExecutionController (Queue Wakeup saat Shutdown)...\n";

    ExecutionController ctrl;
    EngineConfig cfg;
    cfg.execution_mode = ExecutionMode::Sequential; // Maks 1 slot
    cfg.queue_timeout_ms = 0; // Tunggu tanpa batas waktu
    ctrl.update_config(cfg);

    std::unique_ptr<ExecutionController::Guard> slot1;
    require(ctrl.acquire_slot(slot1) == OperationStatus::Success, "Slot pertama harus berhasil");

    std::atomic<bool> thread2_started{false};
    std::atomic<bool> thread2_finished{false};
    OperationStatus thread2_status = OperationStatus::Success;

    std::thread t2([&]() {
        thread2_started.store(true);
        std::unique_ptr<ExecutionController::Guard> slot2;
        thread2_status = ctrl.acquire_slot(slot2);
        thread2_finished.store(true);
    });

    while (!thread2_started.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    require(!thread2_finished.load(), "Thread 2 seharusnya masih memblokir menunggu slot");

    // Panggil shutdown saat slot1 masih dipegang
    ctrl.shutdown();

    t2.join();
    require(thread2_finished.load(), "Thread 2 harus terbangun setelah shutdown()");
    require(thread2_status == OperationStatus::ErrorShutdown,
            "Thread 2 harus menerima ErrorShutdown");
}

// ============================================================================
// 4. Uji GenerationSessionManager: Perlindungan LRU untuk Sesi Aktif
// ============================================================================
void test_session_manager_lru_protection() {
    std::cout << "[4/8] Menguji GenerationSessionManager (Proteksi Eviksi Sesi Aktif)...\n";

    EngineConfig cfg;
    cfg.session.max_active_sessions = 2;

    GenerationSessionManager mgr;

    // Buat sesi 1 dan pegang SessionLease (simulasi sedang dipakai inferensi)
    auto s1 = mgr.get_or_create("model_a.json", "s1", cfg);
    std::weak_ptr<GenerationSession> s1_weak = s1;
    SessionLease active_lease_s1(s1);
    s1.reset(); // Lepas shared_ptr lokal; lease + map masih memegang

    // Buat sesi 2 (idle) lalu sentuh s1 agar s2 menjadi kandidat LRU terbelakang
    std::weak_ptr<GenerationSession> s2_weak;
    {
        auto s2 = mgr.get_or_create("model_b.json", "s2", cfg);
        s2_weak = s2;
    }
    { auto touch = mgr.get_or_create("model_a.json", "s1", cfg); (void)touch; }

    require(!s2_weak.expired(), "Sesi s2 harus masih ada sebelum eviksi dipicu");

    // Buat sesi 3 (melebihi max_active_sessions = 2) -> Harus mengeviksi s2, BUKAN s1!
    {
        auto s3 = mgr.get_or_create("model_c.json", "s3", cfg);
    }

    require(!s1_weak.expired(),
            "Sesi s1 yang sedang aktif TIDAK boleh dieviksi oleh LRU!");
    require(s2_weak.expired(),
            "Sesi s2 yang idle seharusnya sudah dieviksi oleh LRU");

    // Verifikasi registry masih mengembalikan s1 yang sama
    auto s1_check = mgr.get_or_create("model_a.json", "s1", cfg);
    require(!s1_weak.expired() && s1_check.get() == s1_weak.lock().get(),
            "Registry harus mengembalikan instance s1 yang sama");

    mgr.shutdown();
}

// ============================================================================
// 5. Uji BackendManager: Reference Counting Multi-Instance Runtime
// ============================================================================
void test_backend_ref_counting() {
    std::cout << "[5/8] Menguji BackendManager (Multi-Instance Reference Counting)...\n";

    // Pastikan kondisi awal bersih
    BackendManager::shutdown();
    require(!BackendManager::is_initialized(), "Backend harus belum aktif di awal");

    {
        Runtime r1;
        r1.configure_engine(EngineConfig{});
        require(BackendManager::is_initialized(), "Backend harus aktif setelah r1 configure");

        {
            Runtime r2;
            r2.configure_engine(EngineConfig{});
            require(BackendManager::is_initialized(), "Backend harus tetap aktif untuk r2");

            r1.shutdown();
            // KRITIS: r1 mati tidak boleh mematikan backend karena r2 masih hidup!
            require(BackendManager::is_initialized(),
                    "Backend tidak boleh dimatikan selama r2 masih aktif");
        } // r2 keluar scope & shutdown

        require(!BackendManager::is_initialized(),
                "Backend harus otomatis dibebaskan setelah semua Runtime shutdown");
    }
}

// ============================================================================
// 6. Uji PromptCacheManager: Format Kontainer Tunggal .llmcache
// ============================================================================
void test_prompt_cache_container(const std::filesystem::path& temp_dir) {
    std::cout << "[6/8] Menguji PromptCacheManager (.llmcache Binary Container)...\n";

    const auto cache_file = (temp_dir / "session_test.llmcache").string();

    PersistentCacheMetadata meta;
    meta.session_id = "sess-01";
    meta.model_path = "/models/dummy.gguf";
    meta.model_size = 1024;
    meta.model_mtime = 123456789;
    meta.system_prompt = "Be helpful";
    meta.chat_template = "model";
    meta.thinking_mode = "disabled";
    meta.reasoning_format = "none";
    meta.context_size = 4096;
    meta.type_k = 8;
    meta.type_v = 8;
    meta.flash_attn = "auto";
    meta.anchor_turn = 1;

    PersistentCacheEntry entry;
    entry.tokens = {10, 20, 30, 40};
    entry.state = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};

    PromptCacheManager::instance().save_persistent(cache_file, meta, entry);
    require(std::filesystem::is_regular_file(cache_file), "File .llmcache gagal dibuat");

    // Verifikasi load sukses dengan metadata valid
    PersistentCacheEntry loaded;
    require(PromptCacheManager::instance().load_persistent(cache_file, meta, {10, 20, 30, 40}, loaded),
            "Gagal memuat .llmcache dengan metadata yang cocok");
    require(loaded.tokens == entry.tokens && loaded.state == entry.state,
            "Data token atau KV state yang dimuat tidak sesuai");

    // Verifikasi invalidasi saat kuantisasi KV (type_k) berubah
    auto bad_meta = meta;
    bad_meta.type_k = 1;
    PersistentCacheEntry ignored;
    require(!PromptCacheManager::instance().load_persistent(cache_file, bad_meta, {10, 20, 30, 40}, ignored),
            "Cache harus ditolak jika type_k berubah");

    // Verifikasi deteksi korupsi bit (checksum)
    {
        std::fstream corrupt(cache_file, std::ios::in | std::ios::out | std::ios::binary);
        corrupt.seekp(-1, std::ios::end);
        char b = 0;
        corrupt.read(&b, 1);
        corrupt.seekp(-1, std::ios::end);
        b ^= 0xFF;
        corrupt.write(&b, 1);
    }
    require(!PromptCacheManager::instance().load_persistent(cache_file, meta, {10, 20, 30, 40}, ignored),
            "Cache yang korup harus ditolak oleh verifikasi checksum");
}

// ============================================================================
// 7. Uji Lifecycle Runtime::generate_async() saat Destruksi / Shutdown Mendadak
// ============================================================================
void test_async_shutdown_safety(const std::filesystem::path& temp_dir) {
    std::cout << "[7/8] Menguji Async Shutdown Safety (Use-After-Free Guard)...\n";

    const auto bad_cfg = (temp_dir / "nonexistent.json").string();
    std::vector<GenerationHandle> handles;

    {
        Runtime rt;
        EngineConfig ecfg;
        ecfg.execution_mode = ExecutionMode::Sequential;
        rt.configure_engine(ecfg);

        for (int i = 0; i < 8; ++i) {
            GenerationRequest req;
            req.prompt = "Test async shutdown " + std::to_string(i);
            handles.push_back(rt.generate_async(bad_cfg, std::move(req)));
        }

        // Shutdown paksa segera selagi antrean async masih berjalan/mengantre
        rt.shutdown();
    } // Destruktor Runtime keluar scope

    // Pastikan seluruh handle selesai dengan aman tanpa crash/hang
    for (auto& h : handles) {
        auto res = h.get();
        require(!res.ok(), "Request yang dibatalkan saat shutdown tidak boleh sukses");
    }
}

// ============================================================================
// 8. Uji JSON parse_number(): independen dari LC_NUMERIC
// ============================================================================
void test_json_parse_number_locale_independent() {
    std::cout << "[8/8] Menguji JSON parse_number() independen dari LC_NUMERIC...\n";

    const char* prev = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = prev ? prev : "C";

    if (!std::setlocale(LC_NUMERIC, "id_ID.UTF-8")) {
        if (!std::setlocale(LC_NUMERIC, "de_DE.UTF-8")) {
            (void)std::setlocale(LC_NUMERIC, "fr_FR.UTF-8");
        }
    }

    auto parsed = json::parse_file(R"({"temperature": 0.65, "top_p": 0.95, "exp": 1.5e2})");

    // Kembalikan locale sebelum require() bisa melempar exception.
    (void)std::setlocale(LC_NUMERIC, saved.c_str());

    const auto& obj = parsed.as_object();
    require(std::abs(obj.at("temperature").as_number() - 0.65) < 1e-9, "temperature gagal diparse");
    require(std::abs(obj.at("top_p").as_number() - 0.95) < 1e-9, "top_p gagal diparse");
    require(std::abs(obj.at("exp").as_number() - 150.0) < 1e-9, "notasi eksponen gagal diparse");
}

// ============================================================================
// 9. Uji API Batch Generation (validasi, handle, anti-deadlock)
// ============================================================================
void test_batch_generation_api() {
    std::cout << "[9/10] Menguji Batch Generation API...\n";

    Runtime rt;
    EngineConfig ecfg;
    ecfg.execution_mode = ExecutionMode::PerSession;
    rt.configure_engine(ecfg);

    // A. Batch kosong -> ErrorInvalidConfig (Mode A & Mode B)
    {
        BatchGenerationRequest empty;
        auto r = rt.generate_batch(empty);
        require(!r.ok() && r.status == OperationStatus::ErrorInvalidConfig,
                "Batch kosong harus ErrorInvalidConfig");

        std::vector<GenerationRequest> no_reqs;
        auto rb = rt.generate_batch("nope.json", no_reqs);
        require(!rb.ok() && rb.status == OperationStatus::ErrorInvalidConfig,
                "Mode B dengan request kosong harus ErrorInvalidConfig");
    }

    // B. Error per item terisolasi: 2 item tanpa config -> 2 error, batch tetap sukses
    {
        BatchGenerationRequest batch;
        GenerationRequest r1;
        r1.prompt = "Halo";
        batch.items.push_back({});
        batch.items[0].request = r1;
        GenerationRequest r2;
        r2.prompt = "Halo lagi";
        batch.items.push_back({});
        batch.items[1].request = r2;

        auto res = rt.generate_batch(batch);
        require(res.ok(), "Batch dengan item invalid tetap harus mengembalikan BatchGenerationResult");
        require(res.value.items.size() == 2, "Jumlah item batch harus 2");
        require(res.value.failed_count() == 2 && res.value.successful_count() == 0,
                "Item tanpa config_path/llm_config harus gagal semua");
        require(res.value.items[0].status == OperationStatus::ErrorInvalidConfig,
                "Item ke-0 harus ErrorInvalidConfig");
    }

    // C. Handle async: cancel() tercermin di is_cancelled() dan get() tetap aman
    {
        BatchGenerationRequest batch;
        auto handle = rt.generate_batch_async(std::move(batch));
        handle.cancel();
        require(handle.is_cancelled(), "BatchGenerationHandle::cancel() harus tercermin");
        auto res = handle.get();
        require(!res.ok(), "Batch kosong yang dibatalkan tidak boleh sukses");
        auto again = handle.get();
        require(!again.ok() && again.status == OperationStatus::ErrorInternal,
                "get() kedua harus menandakan handle tidak valid");
    }

    // D. Anti-deadlock Sequential & Pooled (max_workers 1 dan >1)
    for (auto mode : {ExecutionMode::Sequential, ExecutionMode::Pooled}) {
        EngineConfig cfg;
        cfg.execution_mode = mode;
        cfg.max_concurrency = 2;
        rt.configure_engine(cfg);

        BatchGenerationRequest batch;
        for (size_t i = 0; i < 4; ++i) {
            BatchGenerationItem item;
            item.request.prompt = "Halo " + std::to_string(i);
            batch.items.push_back(std::move(item));
        }
        auto fut = std::async(std::launch::async, [&rt, batch]() {
            return rt.generate_batch(batch);
        });
        require(fut.wait_for(std::chrono::seconds(10)) == std::future_status::ready,
                "generate_batch() deadlock pada mode " + std::string(execution_mode_name(mode)));
        auto res = fut.get();
        require(res.ok() && res.value.items.size() == 4, "Batch mode " +
                std::string(execution_mode_name(mode)) + " harus selesai dengan 4 item");
    }
    // E. Auto-grouping hybrid: 2 stateless identik -> 1 grup multi-seq; context beda &
    // item stateful masing-masing dapat grup sendiri.
    {
        EngineConfig cfg;
        cfg.execution_mode = ExecutionMode::PerSession;
        rt.configure_engine(cfg);

        LlmConfig base;
        base.model.path = "/tidak/ada/model.gguf";
        base.context.n_ctx = 256;

        LlmConfig other = base;
        other.context.n_ctx = 512;

        BatchGenerationRequest batch;
        auto add_item = [&](const LlmConfig& c, const std::string& prompt, bool stateful) {
            BatchGenerationItem item;
            item.llm_config = c;
            item.request.prompt = prompt;
            item.request.reset_generate = !stateful;
            batch.items.push_back(std::move(item));
        };
        add_item(base, "Satu", false);
        add_item(base, "Dua", false);
        add_item(other, "Tiga", false);
        add_item(base, "Empat", true);

        auto res = rt.generate_batch(batch);
        require(res.ok(), "Batch grouping hybrid harus tetap mengembalikan hasil");
        require(res.value.items.size() == 4, "Jumlah item grouping harus 4");
        require(res.value.execution_groups_count == 3,
                "Harus terbentuk 3 grup: multi-seq, context beda, stateful");
        require(res.value.multi_seq_groups_count == 1,
                "Hanya satu grup yang memakai multi-sequence");
    }
}

// ============================================================================
// 10. Uji kuota keras model & antrean giliran (tanpa GGUF)
// ============================================================================
void test_model_residency_gate_quota_and_queue() {
    std::cout << "[10/11] Menguji ModelResidencyGate (Max Loaded Models & Antrean Giliran)...\n";

    ModelResidencyGate gate;
    EngineConfig cfg;
    cfg.max_loaded_models = 2;
    cfg.queue_timeout_ms = 0;
    gate.update_config(cfg);

    std::unique_ptr<ModelResidencyGate::Guard> gA1, gA2, gB;
    require(gate.acquire("/models/A.gguf", gA1) == OperationStatus::Success,
            "A1 harus lolos");
    require(gate.acquire("/models/A.gguf", gA2) == OperationStatus::Success,
            "A2 harus berbagi slot A");
    require(gate.active_model_count() == 1,
            "A1+A2 hanya boleh terhitung 1 model unik");

    require(gate.acquire("/models/B.gguf", gB) == OperationStatus::Success,
            "B harus mengisi slot ke-2");
    require(gate.active_model_count() == 2, "Total model unik harus 2");

    std::atomic<bool> c_acquired{false};
    std::atomic<size_t> max_seen{2};
    OperationStatus c_status = OperationStatus::Success;
    std::thread tC([&]() {
        std::unique_ptr<ModelResidencyGate::Guard> gC;
        c_status = gate.acquire("/models/C.gguf", gC);
        if (c_status == OperationStatus::Success) {
            const size_t cur = gate.active_model_count();
            size_t prev = max_seen.load();
            while (cur > prev && !max_seen.compare_exchange_weak(prev, cur)) {}
            c_acquired.store(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    require(!c_acquired.load(), "Model C TIDAK boleh lolos saat kuota 2 model penuh");

    gB.reset();
    tC.join();
    require(c_status == OperationStatus::Success, "C harus lolos setelah B dilepas");
    require(c_acquired.load(), "Model C harus selesai setelah giliran terbuka");
    require(max_seen.load() <= 2, "Model aktif bersamaan TIDAK boleh melebihi 2");

    std::unique_ptr<ModelResidencyGate::Guard> gD;
    require(gate.acquire("/models/D.gguf", gD) == OperationStatus::Success,
            "D mengisi slot ke-2 setelah C selesai");

    OperationStatus e_status = OperationStatus::Success;
    std::thread tE([&]() {
        std::unique_ptr<ModelResidencyGate::Guard> gE;
        e_status = gate.acquire("/models/E.gguf", gE);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    gate.shutdown();
    tE.join();
    require(e_status == OperationStatus::ErrorShutdown,
            "Waiter harus menerima ErrorShutdown saat shutdown()");
}

// ============================================================================
// 11. Uji abstraksi backend, pin_in_memory & kontrak STT/TTS tanpa model nyata
// ============================================================================
class EmptyMockProvider final : public IBackendProvider {
public:
    std::string name() const override { return "mock-empty"; }
    BackendCapabilities capabilities() const override { return {}; }
    OperationStatus initialize(const EngineConfig&, std::string&) override {
        return OperationStatus::Success;
    }
    void update_config(const EngineConfig&) override {}
    void shutdown() override {}
    std::vector<ResidentModelInfo> resident_models() const override { return {}; }
    void evict_idle_model(const std::string&) override {}
};

void test_backend_abstraction_and_pin() {
    std::cout << "[11/12] Menguji BackendRegistry, pin_in_memory & kontrak STT/TTS...\n";

    BackendRegistry reg;
    EngineConfig cfg;
    auto missing = reg.resolve(ModelModality::Stt, "sherpa_onnx", cfg);
    require(!missing.ok() && missing.status == OperationStatus::ErrorBackendNotAvailable,
            "Backend yang tidak terdaftar harus ErrorBackendNotAvailable");

    reg.register_provider(std::make_shared<EmptyMockProvider>());
    auto unsupported = reg.resolve(ModelModality::Llm, "mock-empty", cfg);
    require(!unsupported.ok() && unsupported.status == OperationStatus::ErrorUnsupportedModality,
            "Provider tanpa capability LLM harus ErrorUnsupportedModality");
    reg.shutdown_all();

    ModelResidencyGate gate;
    cfg.max_loaded_models = 2;
    cfg.queue_timeout_ms = 0;
    gate.update_config(cfg);

    std::unique_ptr<ModelResidencyGate::Guard> gA, gB, gC;
    require(gate.acquire("/models/A.gguf", true, gA) == OperationStatus::Success,
            "A di-pin harus lolos");
    require(gate.acquire("/models/B.gguf", true, gB) == OperationStatus::Success,
            "B di-pin harus lolos (slot ke-2)");
    require(gate.occupied_slot_count() == 2, "Dua model pinned harus menempati 2 slot");

    const auto saturated = gate.acquire("/models/C.gguf", false, gC);
    require(saturated == OperationStatus::ErrorBusy,
            "Model baru harus gagal cepat (ErrorBusy) bila semua slot di-pin");

    gate.unpin("/models/B.gguf");
    gB.reset();
    require(gate.acquire("/models/C.gguf", false, gC) == OperationStatus::Success,
            "Setelah B di-unpin & dilepas, C harus bisa masuk");
    require(gate.occupied_slot_count() == 2, "Occupied tetap 2 (A pinned + C active)");

    Runtime rt;
    rt.configure_engine(EngineConfig{});
    SttRequest sr;
    sr.audio.samples = {0.0f, 0.0f};
    sr.audio.sample_rate = 16000;
    auto stt_res = rt.transcribe(SttConfig{}, sr);
    require(!stt_res.ok() &&
            (stt_res.status == OperationStatus::ErrorBackendNotAvailable ||
             stt_res.status == OperationStatus::ErrorModelNotFound ||
             stt_res.status == OperationStatus::ErrorModelLoadFailed ||
             stt_res.status == OperationStatus::ErrorInvalidConfig),
            "STT tanpa model/backend aktif harus gagal dengan status yang jelas");
    auto stt_bad = rt.transcribe(SttConfig{}, SttRequest{});
    require(!stt_bad.ok() && stt_bad.status == OperationStatus::ErrorInvalidInput,
            "SttRequest kosong harus ErrorInvalidInput");

    TtsRequest tr;
    tr.text = "halo";
    auto tts_res = rt.synthesize(TtsConfig{}, tr, false);
    require(!tts_res.ok() &&
            (tts_res.status == OperationStatus::ErrorBackendNotAvailable ||
             tts_res.status == OperationStatus::ErrorModelNotFound ||
             tts_res.status == OperationStatus::ErrorModelLoadFailed ||
             tts_res.status == OperationStatus::ErrorInvalidConfig),
            "TTS tanpa model/backend aktif harus gagal dengan status yang jelas");
    auto tts_bad = rt.synthesize(TtsConfig{}, TtsRequest{}, false);
    require(!tts_bad.ok() && tts_bad.status == OperationStatus::ErrorInvalidInput,
            "TtsRequest kosong harus ErrorInvalidInput");
}

void test_stt_tts_config_detection(const std::filesystem::path& temp_dir) {
    std::cout << "[12/12] Menguji deteksi & parsing config STT/TTS...\n";

    const auto stt_path = temp_dir / "stt.json";
    {
        std::ofstream f(stt_path);
        f << R"({"backend":"sherpa_onnx","pin_in_memory":true,
                 "model":{"model_dir":"/models/whisper-id","type":"whisper",
                          "language":"id","n_threads":2},
                 "decoding":{"enable_vad":true,"vad_threshold":0.6}})";
    }
    require(utils::detect_config_type(stt_path.string()) == utils::ConfigType::Stt,
            "Config dengan decoding/model_dir harus terdeteksi sebagai STT");
    const auto stt_cfg = load_stt_config(stt_path.string());
    require(stt_cfg.backend == "sherpa_onnx" && stt_cfg.pin_in_memory,
            "STT backend & pin_in_memory harus terbaca");
    require(stt_cfg.model.model_dir == "/models/whisper-id" &&
            stt_cfg.model.type == "whisper" && stt_cfg.model.language == "id",
            "Field model STT harus terbaca");
    require(stt_cfg.decoding.enable_vad &&
            std::fabs(stt_cfg.decoding.vad_threshold - 0.6f) < 1e-6,
            "Field decoding STT harus terbaca");

    const auto tts_path = temp_dir / "tts.json";
    {
        std::ofstream f(tts_path);
        f << R"({"backend":"sherpa_onnx","pin_in_memory":true,
                 "model":{"type":"vits","model_path":"/models/piper-id.onnx",
                          "tokens_path":"/models/tokens.txt","data_dir":"/models/espeak",
                          "n_threads":2},
                 "synthesis":{"default_speed":1.1,"noise_scale":0.5}})";
    }
    require(utils::detect_config_type(tts_path.string()) == utils::ConfigType::Tts,
            "Config dengan synthesis/data_dir harus terdeteksi sebagai TTS");
    const auto tts_cfg = load_tts_config(tts_path.string());
    require(tts_cfg.pin_in_memory && tts_cfg.model.type == "vits" &&
            tts_cfg.model.data_dir == "/models/espeak",
            "Field TTS harus terbaca");
    require(std::fabs(tts_cfg.synthesis.default_speed - 1.1f) < 1e-6 &&
            std::fabs(tts_cfg.synthesis.noise_scale - 0.5f) < 1e-6,
            "Field synthesis TTS harus terbaca");

    const auto bad_path = temp_dir / "bad_stt.json";
    {
        std::ofstream f(bad_path);
        f << R"({"model":{"n_threads":2}})";
    }
    bool threw = false;
    try {
        (void)load_stt_config(bad_path.string());
    } catch (const std::runtime_error&) {
        threw = true;
    }
    require(threw, "STT tanpa model_dir/encoder_path harus ditolak");
}

void test_open_rknpu2_context_resolution() {
    LlmConfig config;
    config.context.n_ctx = 8192;
    require(config.resolved_open_rknpu2_context_tokens() == 8192,
            "NPU context defaults to generic context.n_ctx");
    config.open_rknpu2.context_tokens = 2048;
    require(config.resolved_open_rknpu2_context_tokens() == 2048,
            "explicit open_rknpu2.context_tokens overrides generic context");
}

void test_open_rknpu2_config_parse(const std::filesystem::path& temp_dir) {
    const auto path = temp_dir / "open-rknpu2-llm.json";
    {
        std::ofstream file(path);
        file << R"({
          "backend":"open_rknpu2",
          "model":{"path":"/models/test.rkopen"},
          "context":{"n_ctx":8192},
          "sampler":{"mode":"standard","temperature":0.35,"top_p":0.9,"top_k":30,
                     "min_p":0.05,"penalty_last_n":64,"penalty_repeat":1.1,
                     "penalty_freq":0.2,"penalty_present":0.1,"seed":42},
          "open_rknpu2":{"context_tokens":4096,"prefill_chunk_tokens":128,
              "prefill_lanes":2,"compute_threads":4,"npu_core_mask":7,
              "cpu_affinity_mask":240,"autotune_enabled":false,
              "tuning_cache_path":"/cache/rknpu","attention_tile_tokens":128}
        })";
    }
    const auto config = load_llm_config(path.string());
    require(config.backend == "open_rknpu2" && config.model.path == "/models/test.rkopen",
            "NPU backend and model selector parse");
    require(config.open_rknpu2.context_tokens == 4096 &&
            config.open_rknpu2.prefill_chunk_tokens == 128 &&
            config.open_rknpu2.prefill_lanes == 2 && config.open_rknpu2.npu_core_mask == 7,
            "NPU context/prefill/core options parse");
    require(config.open_rknpu2.compute_threads == 4 &&
            config.open_rknpu2.cpu_affinity_mask == 240 &&
            !config.open_rknpu2.autotune_enabled &&
            config.open_rknpu2.tuning_cache_path == "/cache/rknpu" &&
            config.open_rknpu2.attention_tile_tokens == 128,
            "NPU CPU/tuning/tile options parse");
    require(config.sampler.mode == "standard" && config.sampler.temperature == 0.35f &&
            config.sampler.top_p == 0.9f && config.sampler.top_k == 30 &&
            config.sampler.min_p == 0.05f && config.sampler.penalty_last_n == 64 &&
            config.sampler.penalty_repeat == 1.1f && config.sampler.penalty_freq == 0.2f &&
            config.sampler.penalty_present == 0.1f && config.sampler.seed == 42,
            "sampler config fields parse for the native adapter");
}

void test_open_rknpu2_rejects_unsupported_sampler_mode() {
    Runtime runtime;
    runtime.configure_engine(EngineConfig{});
    LlmConfig config;
    config.backend = "open_rknpu2";
    config.model.path = "/not-loaded-by-this-validation-test.rkopen";
    config.sampler.mode = "dry";
    GenerationRequest request;
    request.prompt = "test";
    request.max_tokens = 4;
    const auto result = runtime.generate(config, request);
    require(!result.ok() && result.error_message.find("mode 'dry' belum didukung") != std::string::npos,
            "unsupported sampler modes fail clearly instead of being silently ignored");
}

} // namespace

int main() {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temp_dir = std::filesystem::temp_directory_path() /
        ("simulacrum-fixes-test-" + std::to_string(unique));

    try {
        std::filesystem::create_directories(temp_dir);

        test_embedding_render();
        test_stream_buffer();
        test_execution_controller_shutdown();
        test_session_manager_lru_protection();
        test_backend_ref_counting();
        test_prompt_cache_container(temp_dir);
        test_async_shutdown_safety(temp_dir);
        test_json_parse_number_locale_independent();
        test_batch_generation_api();
        test_model_residency_gate_quota_and_queue();
        test_backend_abstraction_and_pin();
        test_stt_tts_config_detection(temp_dir);
        test_open_rknpu2_context_resolution();
        test_open_rknpu2_config_parse(temp_dir);
        test_open_rknpu2_rejects_unsupported_sampler_mode();

        std::filesystem::remove_all(temp_dir);
        std::cout << "\n==> SEMUA TEST PERBAIKAN BERHASIL LULUS!\n";
        return 0;
    } catch (const std::exception& e) {
        std::filesystem::remove_all(temp_dir);
        std::cerr << "\n[ERROR] " << e.what() << '\n';
        return 1;
    }
}
