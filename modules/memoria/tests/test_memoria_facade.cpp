#include "memoria/memoria.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace simulacrum::memoria;

int main() {
    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto dir  = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
                      ("memoria-facade-" + std::to_string(tick));
    std::filesystem::create_directories(dir);

    int exit_code = 0;
    try {
        MemoriaConfig cfg;
        cfg.storage_dir        = dir.string();
        cfg.fingerprint_policy = FingerprintMismatchPolicy::LexicalFallback;

        MemoriaStore store;
        if (!store.open(cfg, nullptr).ok()) {
            throw std::runtime_error("open MemoriaStore via umbrella header failed");
        }
        auto p = store.add("persona.identity", {
            {"llm_content", {{"name", "Memoria"}, {"role", "Memory Core"}, {"text", "Siap melayani."}}}
        });
        if (!p.ok() || !p.value.system.is_resident_ram) {
            throw std::runtime_error("add persona.identity failed");
        }
        auto d = store.add("atomic.fact", {
            {"metadata", {{"entities", {"memoria-core"}}}},
            {"llm_content", {{"text", "Simulacrum::MemoriaCore bebas llama.cpp."}}}
        });
        if (!d.ok()) throw std::runtime_error("add atomic.fact failed");

        RecallRequest rq;
        rq.query_text = "memoria-core llama.cpp";
        auto res = store.recall(rq);
        if (!res.ok() || res.value.hits.empty()) {
            throw std::runtime_error("umbrella lexical recall failed");
        }
        std::cout << "[PASS] memoria umbrella facade smoke test\n";
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] " << e.what() << "\n";
        exit_code = 1;
    }

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return exit_code;
}
