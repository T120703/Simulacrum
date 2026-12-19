// Integration test dengan runtime-engine + model EmbeddingGemma nyata.
// Auto-SKIP (exit 0) bila model tidak ditemukan.
// Env: LLAMA_SEED_EMBED_MODEL=/path/to/embedding.gguf
#include "intent-recognizer/intent_recognizer.hpp"
#include "intent-recognizer/runtime_embedding_adapter.hpp"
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