#include "consilium/consilium.hpp"
#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium;
namespace fs = std::filesystem;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string find_model() {
    for (const char* key : {"SIMULACRUM_CONSILIUM_EMB_CONFIG", "SIMULACRUM_CONSILIUM_EMB_MODEL",
                            "SIMULACRUM_LLAMA_EMB_MODEL"}) {
        if (const char* value = std::getenv(key); value && *value && fs::is_regular_file(value)) return value;
    }
    for (const auto& path : {"model/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf",
                             "model/embeddinggemma-2-Q8_0/embeddinggemma-2-Q8_0.gguf",
                             "/media/edelweiss/nvme/Documents/llm/embeddinggemma-300m-Q4_0/embeddinggemma-300m-Q4_0.gguf"}) {
        if (fs::is_regular_file(path)) return path;
    }
    return {};
}

bool contains_gemma(const std::string& text) {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower.find("gemma") != std::string::npos;
}

void check_adapter_contract() {
    runtime::MachinaEmbeddingAdapter adapter;
    require(!adapter.ready() && adapter.dimension() == 0, "adapter initial state");
    require(adapter.identity_fingerprint().empty() && adapter.embed("text").empty(), "not-ready outputs");
    require(adapter.embed_batch({"a", "b"}).empty(), "not-ready batch returns empty");
    require(!adapter.initialize("/absent/consilium-model.gguf"), "missing model rejected");
    require(!adapter.ready(), "failed initialize remains not-ready");
}
}

int main() {
    try {
        check_adapter_contract();
        std::cout << "[PASS] MachinaEmbeddingAdapter contract validation\n";
        const std::string source = find_model();
        if (source.empty()) {
            std::cout << "SKIP: set SIMULACRUM_CONSILIUM_EMB_MODEL or SIMULACRUM_CONSILIUM_EMB_CONFIG\n";
            return 77;
        }

        const fs::path temp = fs::temp_directory_path() /
            ("consilium-live-embedding-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(temp);
        try {
            auto adapter = std::make_shared<runtime::MachinaEmbeddingAdapter>();
            require(adapter->initialize(source), "Machina embedding model initialization failed: " + source);
            require(adapter->ready() && adapter->dimension() > 0, "embedding model dimension");
            std::cout << "Model: " << source << " | dim=" << adapter->dimension() << "\n";

            const bool gemma = contains_gemma(source);
            const int mrl = adapter->dimension() >= 256 ? 256 : 0;
            const std::string example_prefix = gemma ? "title: none | text: {text}" : "";
            const std::string query_prefix = gemma ? "task: classification | query: {text}" : "";
            const std::string definitions = std::string(R"JSON({
              "schema_version":1,
              "preprocess":{"split":{"enabled":true,"delimiters":[",",";"],"connectors":["lalu"]}},
              "embedding":{"centering":true,"example_prefix":")JSON") + example_prefix +
              R"JSON(","query_prefix":")JSON" + query_prefix + R"JSON(","mrl_dimension":)JSON" +
              std::to_string(mrl) + R"JSON(,"background_examples":["hari ini cuaca cerah","what is the weather today"]},
              "gates":[{"schema_version":1,"depth":0,"lane":"classification","mode":"semantic",
                "scoring":{"threshold":0.15},"packs":["live"]}],
              "packs":[{"schema_version":1,"pack_id":"live","emit_rules":[
                {"name":"debug","kind":"action","when":{"conditions":[{"source":"intent","key":"intent.code_debug","op":"active"}]}},
                {"name":"recall","kind":"goal","when":{"conditions":[{"source":"intent","key":"intent.memory_recall","op":"active"}]}}
              ]}],
              "records":[
                {"key":"intent.code_debug","pack_id":"live","threshold":0.15,"examples":["tolong debug bug di kode program","perbaiki compile error pada file cpp","fix the bug in this source code"]},
                {"key":"intent.memory_recall","pack_id":"live","threshold":0.15,"examples":["apa yang saya katakan sebelumnya","ulangi jawaban kamu tadi","what did I say earlier"]}
              ]})JSON";
            auto pipeline_defs = intentio::parse_pipeline_definitions(definitions);
            auto cached_pipeline = std::make_shared<intentio::IntentPipeline>(pipeline_defs, adapter);
            auto store=std::make_shared<voluntas::SqliteAgendaStore>();
            require(store->open((temp / "agenda.sqlite").string()), "Voluntas SQLite open failed");
            auto voluntas = std::make_shared<voluntas::VoluntasEngine>(store);
            ConsiliumCoordinator coordinator(cached_pipeline, voluntas);
            TurnInput turn{"live-session", "live-turn-1", 1000, 0, {}};
            turn.query.text = "tolong perbaiki error kode cpp ini, lalu apa yang saya katakan tadi?";
            auto outcome = coordinator.process_turn(turn);
            require(outcome.intentio_result.ok(), "Intentio processing failed");
            require(!outcome.dispatched_intentions.empty(), "no intention dispatched to Voluntas");
            auto selected = voluntas->select_next(1100, "live-session");
            require(selected.has_selection, "Voluntas did not select live intention");
            std::cout << "[PASS] Live GGUF embedding -> Intentio -> Voluntas (dispatched="
                      << outcome.dispatched_intentions.size() << ")\n";
            adapter->shutdown();
            fs::remove_all(temp);
            return 0;
        } catch (...) {
            std::error_code ignored;
            fs::remove_all(temp, ignored);
            throw;
        }
    } catch (const std::exception& error) {
        std::cerr << "LIVE EMBEDDING TEST FAILED: " << error.what() << '\n';
        return 1;
    }
}
