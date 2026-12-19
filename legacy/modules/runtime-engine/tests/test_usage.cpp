// Contoh & tes penggunaan runtime-engine (API publik).
// Menunjukkan: konfigurasi engine, generate sinkron/async, streaming,
// manajemen sesi, embedding, serta penanganan error/shutdown.
//
// Tes yang memerlukan model akan di-skip otomatis bila file model tidak ada,
// sehingga tetap aman dijalankan di lingkungan tanpa model GGUF.

#include "runtime-engine/runtime.hpp"
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/embedding_result.hpp"
#include "runtime-engine/generation_handle.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum::engine;

namespace {

void require(bool condition, const std::string& msg) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + msg);
}

// --- Util: cari model kecil yang tersedia untuk demo ---
struct ModelPaths {
    std::string llm;
    std::string embedding;
};

ModelPaths find_models() {
    ModelPaths m;
    if (const char* env = std::getenv("LAM_TEST_MODEL")) {
        if (std::filesystem::is_regular_file(env)) m.llm = env;
    }
    const std::vector<std::string> llm_candidates = {
        "model/josiefied-qwen3-0.6b-abliterated-v1.q8_0/josiefied-qwen3-0.6b-abliterated-v1.q8_0.gguf",
        "model/MiniCPM5-1B-Q4_K_M/MiniCPM5-1B-Q4_K_M.gguf",
    };
    const std::vector<std::string> emb_candidates = {
        "model/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
        "model/embeddinggemma-2-Q8_0/embeddinggemma-2-Q8_0.gguf",
    };
    for (const auto& p : llm_candidates) {
        if (std::filesystem::is_regular_file(p)) { m.llm = p; break; }
    }
    for (const auto& p : emb_candidates) {
        if (std::filesystem::is_regular_file(p)) { m.embedding = p; break; }
    }
    return m;
}

// ============================================================================
// 1) Konfigurasi engine & penanganan error dasar
// ============================================================================
void usage_configure_and_errors(Runtime& rt) {
    std::cout << "[1/7] Konfigurasi EngineConfig & validasi error...\n";

    // Konfigurasi engine secara in-memory (tanpa file JSON).
    EngineConfig ecfg;
    ecfg.execution_mode = ExecutionMode::PerSession; // paralel antar sesi
    ecfg.max_queue_size = 0;      // 0 = antrean tanpa batas
    ecfg.queue_timeout_ms = 0;    // 0 = tunggu tanpa batas
    ecfg.load_strategy = LoadStrategy::Lazy;
    ecfg.verbose = false;
    rt.configure_engine(ecfg);

    // Request tidak valid (prompt & messages kosong) -> ErrorInvalidConfig.
    GenerationRequest bad;
    bad.max_tokens = 8;
    auto res = rt.generate("nonexistent-config.json", bad);
    require(!res.ok(), "Request kosong harus gagal");
    require(res.status == OperationStatus::ErrorInvalidConfig ||
            res.status == OperationStatus::ErrorNotReady ||
            res.status == OperationStatus::ErrorInternal,
            "Status error tak terduga: " + std::string(operation_status_name(res.status)));

    // Config path tidak ada -> error terkontrol (bukan crash).
    GenerationRequest req;
    req.prompt = "Halo";
    req.max_tokens = 8;
    auto res2 = rt.generate("path/yang/tidak/ada.json", req);
    require(!res2.ok(), "Config tidak ada harus mengembalikan error");

    std::cout << "      -> error path/config ditangani: "
              << operation_status_name(res2.status) << "\n";
}

// ============================================================================
// 2) Generasi sinkron dengan LlmConfig in-memory (tanpa file JSON)
// ============================================================================
void usage_generate_sync(const std::string& model_path) {
    std::cout << "[2/7] Generasi sinkron (LlmConfig in-memory)...\n";

    Runtime rt;
    EngineConfig ecfg;
    ecfg.execution_mode = ExecutionMode::PerSession;
    rt.configure_engine(ecfg);

    // Bangun konfigurasi LLM langsung di memori.
    LlmConfig llm;
    llm.model.path = model_path;
    llm.model.n_gpu_layers = 0;          // CPU-only contoh
    llm.context.n_ctx = 512;
    llm.context.n_batch = 256;
    llm.context.n_threads = std::max(1, (int)std::thread::hardware_concurrency());
    llm.sampler.mode = "standard";
    llm.sampler.temperature = 0.7f;
    llm.sampler.top_p = 0.95f;
    llm.sampler.top_k = 20;
    llm.sampler.seed = 42;
    llm.session_id = "demo-sync";
    llm.system_prompt = "You are a helpful assistant. Answer briefly.";

    GenerationRequest req;
    req.prompt = "Sebutkan satu warna primer.";
    req.max_tokens = 32;
    req.reset_generate = true; // mulai bersih untuk sesi ini

    auto result = rt.generate(llm, req, /*stream=*/false, /*collect_metrics=*/true);
    if (!result.ok()) {
        throw std::runtime_error(std::string("generate gagal: ") +
                                 operation_status_name(result.status) + " - " + result.error_message);
    }

    std::cout << "      Teks      : \"" << result.value.text << "\"\n";
    std::cout << "      Finish    : " << finish_reason_name(result.value.finish_reason) << "\n";
    std::cout << "      Gen token : " << result.value.metrics.gen_tokens << "\n";
    std::cout << "      TTFT (ms) : " << result.value.metrics.ttft_ms << "\n";
    std::cout << "      TPS       : " << result.value.metrics.generation_tps << "\n";

    require(result.value.success, "result.success harus true");
}

// ============================================================================
// 3) Streaming token & callback reasoning (chat messages)
// ============================================================================
void usage_streaming_chat(const std::string& model_path) {
    std::cout << "[3/7] Streaming + chat messages...\n";

    Runtime rt;
    rt.configure_engine(EngineConfig{});

    // 3a. Thinking disabled -> jawaban harus langsung keluar ke on_token & text
    {
        LlmConfig llm;
        llm.model.path = model_path;
        llm.context.n_ctx = 512;
        llm.context.n_batch = 256;
        llm.session_id = "demo-stream-nothink";
        llm.chat_template = "model";
        llm.thinking_mode = "disabled";
        llm.system_prompt = "You are a helpful assistant.";

        GenerationRequest req;
        req.messages.push_back({"user", "Jawab dengan satu kata: ibu kota Indonesia?"});
        req.max_tokens = 32;
        req.strip_thinking = true;

        std::string streamed;
        req.on_token = [&streamed](const std::string& piece) {
            streamed += piece;
        };

        auto result = rt.generate(llm, req, /*stream=*/true, /*collect_metrics=*/true);
        if (!result.ok()) {
            throw std::runtime_error(std::string("streaming gagal: ") +
                                     operation_status_name(result.status) + " - " + result.error_message);
        }

        std::cout << "      [no-think] Streamed  : \"" << streamed << "\"\n";
        std::cout << "      [no-think] Final text: \"" << result.value.text << "\"\n";
        require(result.value.success, "Streaming result.success harus true");
        require(streamed == result.value.text, "Streamed harus sama persis dengan Final text");
        require(!result.value.text.empty(), "Final text tidak boleh kosong saat thinking_mode=disabled");
    }

    // 3b. Thinking auto + max_tokens cukup -> reasoning & final text terpisah bersih
    {
        LlmConfig llm;
        llm.model.path = model_path;
        llm.context.n_ctx = 1024;
        llm.context.n_batch = 256;
        llm.session_id = "demo-stream-think";
        llm.chat_template = "model";
        llm.thinking_mode = "auto";
        llm.system_prompt = "You are a helpful assistant.";

        GenerationRequest req;
        req.messages.push_back({"user", "Jawab dengan satu kata: ibu kota Indonesia?"});
        req.max_tokens = 1024; // cukup untuk menyelesaikan <think>...</think> + jawaban
        req.strip_thinking = true;

        std::string streamed;
        std::string streamed_reasoning;
        req.on_token = [&streamed](const std::string& piece) {
            streamed += piece;
        };
        req.on_reasoning = [&streamed_reasoning](const std::string& piece) {
            streamed_reasoning += piece;
        };
        req.on_prompt_ready = [](size_t prompt_tokens) {
            std::cout << "      [think] Prompt tokens siap: " << prompt_tokens << "\n";
        };

        auto result = rt.generate(llm, req, /*stream=*/true, /*collect_metrics=*/true);
        if (!result.ok()) {
            throw std::runtime_error(std::string("streaming think gagal: ") +
                                     operation_status_name(result.status) + " - " + result.error_message);
        }

        std::cout << "      [think] Reasoning : \"" << result.value.reasoning_text << "\"\n";
        std::cout << "      [think] Final text: \"" << result.value.text << "\"\n";
        std::cout << "      [think] Finish    : " << finish_reason_name(result.value.finish_reason) << "\n";

        require(result.value.success, "Streaming think result.success harus true");
        require(streamed == result.value.text, "Streamed content harus sama dengan result.text");
        require(streamed_reasoning == result.value.reasoning_text,
                "Streamed reasoning harus sama dengan result.reasoning_text");
        require(result.value.text.find("</think>") == std::string::npos,
                "Tag </think> tidak boleh bocor ke Final text");
    }
}
// ============================================================================
// 4) Generasi asynchronous + cancel
// ============================================================================
void usage_async_and_cancel(const std::string& model_path) {
    std::cout << "[4/7] Generasi async & cancel...\n";

    Runtime rt;
    rt.configure_engine(EngineConfig{});

    LlmConfig llm;
    llm.model.path = model_path;
    llm.context.n_ctx = 512;
    llm.context.n_batch = 256;
    llm.session_id = "demo-async";

    // 4a. Async normal: get() memblokir hingga selesai.
    {
        GenerationRequest req;
        req.prompt = "Hitung 1+1 =";
        req.max_tokens = 16;
        GenerationHandle handle = rt.generate_async(llm, std::move(req), false, false);

        // Polling non-blocking opsional:
        while (!handle.is_done()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        auto res = handle.get();
        if (!res.ok()) {
            throw std::runtime_error(std::string("async gagal: ") + res.error_message);
        }
        std::cout << "      Async result: \"" << res.value.text << "\"\n";
    }

    // 4b. Cancel: batalkan request yang sedang/akan berjalan.
    {
        GenerationRequest req;
        req.prompt = "Tuliskan cerita panjang tentang samudra.";
        req.max_tokens = 256;
        GenerationHandle handle = rt.generate_async(llm, std::move(req));

        // Minta pembatalan; cancel() aman dipanggil kapan saja.
        handle.cancel();
        auto res = handle.get(); // menunggu hingga worker benar-benar berhenti
        std::cout << "      Cancelled -> ok=" << res.ok()
                  << " finish=" << finish_reason_name(res.value.finish_reason) << "\n";
        // Setelah cancel, hasil bisa Cancelled/sukses-tercancel/error tergantung timing.
        // Yang penting handle selesai dengan aman (get() mengembalikan) tanpa crash/hang.
        (void)res;
    }
}

// ============================================================================
// 5) Sesi, reset KV, dan reuse konteks
// ============================================================================
void usage_sessions(const std::string& model_path) {
    std::cout << "[5/7] Manajemen sesi & reset KV...\n";

    Runtime rt;
    EngineConfig ecfg;
    ecfg.session.default_session_id = "default";
    ecfg.session.max_active_sessions = 3;
    rt.configure_engine(ecfg);

    LlmConfig llm;
    llm.model.path = model_path;
    llm.context.n_ctx = 512;
    llm.session_id = "sess-A";

    // Turn 1 pada sesi A
    GenerationRequest r1;
    r1.session_id = "sess-A";
    r1.prompt = "Ingat kata: MERAH.";
    r1.max_tokens = 16;
    r1.reset_generate = true; // hapus KV sesi sebelum request ini
    auto res1 = rt.generate(llm, r1);
    require(res1.ok(), "turn 1 gagal: " + res1.error_message);

    // Reset eksplisit sesi
    rt.reset_session(llm.model.path, "sess-A"); // atau rt.reset_session("sess-A")
    rt.reset_all_sessions(llm.model.path);

    std::cout << "      Sesi di-reset tanpa error.\n";
}

// ============================================================================
// 6) Embedding (single & batch) dengan EmbeddingConfig in-memory
// ============================================================================
void usage_embedding(const std::string& emb_model_path) {
    std::cout << "[6/7] Embedding single & batch...\n";

    Runtime rt;
    rt.configure_engine(EngineConfig{});

    // Untuk embedding in-memory config via file path tidak tersedia di API
    // (embed menerima config_path). Kita demonstrasikan penanganan error
    // dan bentuk request yang benar; jalur sukses butuh file embedding.json.
    // Di sini kita bangun request batch yang valid secara struktur.
    BatchEmbeddingRequest batch;
    EmbeddingRequest a; a.text = "dokumen pertama";
    EmbeddingRequest b; b.text = "dokumen kedua";
    b.prompt = "passage: {text}"; // contoh preprocessing template
    batch.requests = {a, b};
    require(batch.valid(), "batch request harus valid");
    require(a.render() == "dokumen pertama", "render tanpa template = text");
    require(b.render() == "passage: dokumen kedua", "render template salah");

    // Panggilan dengan path config yang tidak ada -> error terkontrol.
    // (API dapat mengembalikan error batch-level atau per-item tergantung jalur kegagalan;
    //  yang penting tidak crash dan status dapat diperiksa.)
    auto bad = rt.embed_batch("nonexistent-embedding.json", batch);
    if (!bad.ok()) {
        std::cout << "      Struktur batch & render OK; error embed: "
                  << operation_status_name(bad.status) << "\n";
    } else {
        std::cout << "      Struktur batch & render OK; batch ok, item gagal="
                  << bad.value.failed_count() << "\n";
    }

    (void)emb_model_path; // model embedding dapat dipakai bila ada embedding.json
}

// ============================================================================
// 7) Shutdown eksplisit & perilaku setelah shutdown
// ============================================================================
void usage_shutdown() {
    std::cout << "[7/7] Shutdown & lifecycle...\n";

    Runtime rt;
    rt.configure_engine(EngineConfig{});

    // shutdown() idempotent dan aman dipanggil berkali-kali.
    rt.shutdown();
    rt.shutdown();

    GenerationRequest req;
    req.prompt = "setelah shutdown";
    req.max_tokens = 4;
    auto res = rt.generate("apa-saja.json", req);
    require(!res.ok(), "generate setelah shutdown harus gagal");
    std::cout << "      Setelah shutdown -> " << operation_status_name(res.status) << "\n";
}

// ============================================================================
// 8) Batch Generation: Mode A (multi-context) & Mode B (multi-sequence)
// ============================================================================
void usage_batch_generation(const std::string& model_path,
                            const std::string& second_model_path) {
    std::cout << "[8/8] Batch generation (multi-context + multi-sequence)...\n";

    Runtime rt;
    EngineConfig ecfg;
    ecfg.execution_mode = ExecutionMode::PerSession;
    rt.configure_engine(ecfg);

    LlmConfig cfg;
    cfg.model.path = model_path;
    cfg.context.n_ctx = 1024;
    cfg.context.n_batch = 128;
    cfg.context.n_ubatch = 128;
    cfg.context.n_seq_max = 2;   // 3 request > 2 slot -> harus daur ulang seq_id
    cfg.context.kv_unified = true;
    cfg.sampler.temperature = 0.1f;

    // Mode B: 3 request dalam 1 ExecutionContext dengan 2 slot seq.
    std::vector<GenerationRequest> reqs(3);
    reqs[0].prompt = "Sebutkan satu huruf: ";
    reqs[1].prompt = "Sebutkan satu angka: ";
    reqs[2].prompt = "Sebutkan satu warna: ";
    for (auto& r : reqs) r.max_tokens = 8;

    auto seq_res = rt.generate_batch(cfg, reqs, /*stream=*/false, /*collect_metrics=*/true);
    require(seq_res.ok(), "Mode B batch harus sukses: " + seq_res.error_message);
    require(seq_res.value.items.size() == 3, "Mode B harus mengembalikan 3 item");
    require(seq_res.value.successful_count() == 3,
            "Mode B semua item harus sukses (got=" + std::to_string(seq_res.value.successful_count()) + ")");
    for (const auto& item : seq_res.value.items) {
        require(item.ok(), "Item Mode B gagal: " + item.error_message);
        require(!item.generation.text.empty(), "Item Mode B harus menghasilkan teks");
        std::cout << "      seq[" << item.input_index << "] finish="
                  << finish_reason_name(item.generation.finish_reason)
                  << " tokens=" << item.generation.generated_tokens.size() << "\n";
    }

    // Mode A: 1 item dengan config valid + 1 item tanpa config -> error terisolasi.
    BatchGenerationRequest mixed;
    BatchGenerationItem good;
    good.llm_config = cfg;
    good.request.prompt = "Balas sangat singkat.";
    good.request.max_tokens = 4;
    mixed.items.push_back(std::move(good));

    BatchGenerationItem bad;
    bad.request.prompt = "Tanpa konfigurasi.";
    bad.request.max_tokens = 4;
    mixed.items.push_back(std::move(bad));

    auto ctx_res = rt.generate_batch(mixed, /*stream=*/false, /*collect_metrics=*/false);
    require(ctx_res.ok(), "Mode A batch harus mengembalikan hasil");
    require(ctx_res.value.items.size() == 2, "Mode A harus mengembalikan 2 item");
    require(ctx_res.value.items[0].ok(), "Item Mode A dengan config harus sukses: " +
            ctx_res.value.items[0].error_message);
    require(!ctx_res.value.items[1].ok(), "Item Mode A tanpa config harus gagal");
    std::cout << "      Mode A: successful=" << ctx_res.value.successful_count()
              << " failed=" << ctx_res.value.failed_count() << "\n";

    // Kuota keras model: generate + batch tetap aman dengan max_loaded_models = 1.
    {
        Runtime quota_rt;
        EngineConfig qcfg;
        qcfg.execution_mode = ExecutionMode::PerSession;
        qcfg.max_loaded_models = 1;
        quota_rt.configure_engine(qcfg);

        GenerationRequest qreq;
        qreq.prompt = "Balas sangat singkat.";
        qreq.max_tokens = 4;
        auto qres = quota_rt.generate(cfg, qreq, /*stream=*/false, /*collect_metrics=*/false);
        require(qres.ok(), "generate dengan max_loaded_models=1 harus sukses: " + qres.error_message);

        auto qbatch = quota_rt.generate_batch(cfg, reqs, /*stream=*/false, /*collect_metrics=*/false);
        require(qbatch.ok(), "batch dengan max_loaded_models=1 harus sukses: " + qbatch.error_message);
        require(qbatch.value.successful_count() == 3,
                "batch dengan max_loaded_models=1 harus menyelesaikan 3 item");
        std::cout << "      Kuota max_loaded_models=1: generate + batch OK\n";
    }

    // Dua model berbeda dengan kuota 1 -> dua gelombang Model Bucket.
    if (!second_model_path.empty() && std::filesystem::is_regular_file(second_model_path)) {
        Runtime wave_rt;
        EngineConfig wcfg;
        wcfg.execution_mode = ExecutionMode::PerSession;
        wcfg.max_loaded_models = 1;
        wave_rt.configure_engine(wcfg);

        LlmConfig cfg_b;
        cfg_b.model.path = second_model_path;
        cfg_b.context.n_ctx = 1024;
        cfg_b.context.n_batch = 128;
        cfg_b.context.n_ubatch = 128;
        cfg_b.context.n_seq_max = 2;
        cfg_b.context.kv_unified = true;
        cfg_b.sampler.temperature = 0.1f;

        BatchGenerationRequest wave;
        for (int i = 0; i < 2; ++i) {
            BatchGenerationItem item;
            item.llm_config = cfg;
            item.request.prompt = "Sebutkan satu huruf: ";
            item.request.max_tokens = 4;
            wave.items.push_back(std::move(item));
        }
        BatchGenerationItem item_b;
        item_b.llm_config = cfg_b;
        item_b.request.prompt = "Sebutkan satu angka: ";
        item_b.request.max_tokens = 4;
        wave.items.push_back(std::move(item_b));

        auto wres = wave_rt.generate_batch(wave, /*stream=*/false, /*collect_metrics=*/false);
        require(wres.ok(), "wave batch harus sukses: " + wres.error_message);
        require(wres.value.successful_count() == 3,
                "semua item wave harus sukses (got=" +
                std::to_string(wres.value.successful_count()) + ")");
        require(wres.value.execution_groups_count == 2,
                "wave harus membentuk 2 grup model");
        require(wres.value.multi_seq_groups_count == 1,
                "hanya grup model pertama yang multi-sequence");
        std::cout << "      Wave 2 model / kuota 1: groups=" << wres.value.execution_groups_count
                  << " multi_seq=" << wres.value.multi_seq_groups_count << "\n";
    }
}

} // namespace

int main() {
    try {
        std::cout << "== runtime-engine: usage tests ==\n";

        // Bagian yang tidak butuh model (selalu jalan)
        {
            Runtime rt;
            usage_configure_and_errors(rt);
        }
        usage_shutdown();

        // Bagian yang butuh model GGUF
        auto models = find_models();
        if (models.llm.empty()) {
            std::cout << "[2-5] SKIP: tidak ada model LLM GGUF di ./model\n";
        } else {
            std::cout << "      Model LLM: " << models.llm << "\n";
            usage_generate_sync(models.llm);
            usage_streaming_chat(models.llm);
            usage_async_and_cancel(models.llm);
            usage_sessions(models.llm);
            const char* second_env = std::getenv("LAM_TEST_MODEL2");
            usage_batch_generation(models.llm, second_env ? second_env : "");
        }

        // Embedding: demo struktur request selalu jalan (di atas), bagian model opsional
        if (models.embedding.empty()) {
            std::cout << "[6]   SKIP jalur model embedding (struktur request tetap diuji)\n";
        }
        // jalankan demo struktur embedding (tidak butuh model nyata)
        {
            std::cout << "[6/7] (struktur) ";
        }
        usage_embedding(models.embedding);

        std::cout << "\n==> SEMUA USAGE TESTS LULUS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "\n[ERROR] " << e.what() << "\n";
        return 1;
    }
}
