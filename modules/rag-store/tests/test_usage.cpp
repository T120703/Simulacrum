#include "rag-store/rag_store.hpp"
#include "rag-store/store_manager.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace simulacrum::rag;

int main() {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temp_dir = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
                          ("rag-store-usage-" + std::to_string(unique));
    std::filesystem::create_directories(temp_dir);

    try {
        RagStoreManager mgr;
        ManagerConfig mcfg;
        mcfg.max_total_ram_bytes = 40ull * 1024ull * 1024ull;
        mcfg.flush_on_evict = true;
        if (!mgr.configure(mcfg)) {
            throw std::runtime_error("Gagal configure manager");
        }

        StoreConfig scfg;
        scfg.db_path   = (temp_dir / "docs.sqlite").string();
        scfg.dimension = 4;
        scfg.precision = VectorPrecision::Float16;
        scfg.metric    = DistanceMetric::Cosine;
        scfg.space_id  = "demo-embed-v1";
        scfg.max_ram_bytes = 20ull * 1024ull * 1024ull;
        scfg.full_policy   = FullPolicy::Reject;

        {
        auto lease_res = mgr.acquire("docs", scfg);
        if (!lease_res) {
            throw std::runtime_error(std::string("Acquire gagal: ") + lease_res.error_message);
        }
        auto& lease = lease_res.value;

        BatchUpsertRequest batch;
        batch.requests.push_back({"doc-1", {0.9f, 0.1f, 0.0f, 0.0f}, "Panduan CMake", {{"topic", "build"}}});
        batch.requests.push_back({"vec-2", {0.1f, 0.9f, 0.0f, 0.0f}, std::nullopt, {{"topic", "memory"}}});
        auto bres = lease->upsert_batch(batch);
        if (!bres || bres.value.failed_count() > 0) {
            throw std::runtime_error("Batch upsert gagal");
        }

        SearchRequest q;
        q.query_vector = {1.0f, 0.0f, 0.0f, 0.0f};
        q.top_k = 3;
        q.filter.equals("topic", "build");
        auto sr = lease->search(q, true);
            if (!sr || sr.value.hits.empty()) {
                throw std::runtime_error("Search gagal");
            }

            std::cout << "Hit: " << sr.value.hits[0].id
                      << " score=" << sr.value.hits[0].score
                      << " text=" << sr.value.hits[0].text.value_or("<none>") << "\n";
        }

        mgr.shutdown();
        std::filesystem::remove_all(temp_dir);
        std::cout << "==> USAGE TEST RAG-STORE LULUS\n";
        return 0;
    } catch (const std::exception& e) {
        std::filesystem::remove_all(temp_dir);
        std::cerr << "[ERROR] " << e.what() << "\n";
        return 1;
    }
}
