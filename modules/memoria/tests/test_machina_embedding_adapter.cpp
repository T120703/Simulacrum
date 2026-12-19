#include "memoria/runtime/machina_embedding_adapter.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace simulacrum::memoria;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: memoria-machina-adapter-tests <embedding-config>\n";
        return 2;
    }
    try {
        MachinaEmbeddingAdapter adapter;
        require(!adapter.ready(), "adapter must start not-ready");
        require(adapter.dimension() == 0, "not-ready dimension must be zero");
        require(!adapter.initialize(std::string(argv[1]) + ".missing"),
                "missing embedding config must fail initialization");
        require(!adapter.ready(), "failed initialization must leave adapter not-ready");
        if (!adapter.initialize(argv[1])) {
            std::cout << "SKIP: Machina embedding backend/model is unavailable\n";
            return 77;
        }

        const auto one = adapter.embed("Memoria through Machina");
        require(adapter.ready() && adapter.dimension() > 0, "adapter initialization failed");
        require(static_cast<int32_t>(one.size()) == adapter.dimension(), "single embedding dimension mismatch");
        const auto batch = adapter.embed_batch({"batch first", "", "batch third"});
        require(batch.size() == 3 && static_cast<int32_t>(batch[0].size()) == adapter.dimension() &&
                    batch[1].empty() && static_cast<int32_t>(batch[2].size()) == adapter.dimension(),
                "batch order or per-item failure mapping mismatch");
        const auto identity = adapter.identity();
        require(identity.dimension == adapter.dimension() && !identity.model_id.empty(),
                "Machina embedding identity was not adapted");
        if (identity.normalize) {
            double norm = 0.0;
            for (float value : one) norm += static_cast<double>(value) * value;
            require(std::abs(std::sqrt(norm) - 1.0) < 1e-3, "normalized embedding must have unit norm");
        }
        std::cout << "Memoria Machina embedding adapter passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Memoria Machina adapter test failed: " << error.what() << '\n';
        return 1;
    }
}
