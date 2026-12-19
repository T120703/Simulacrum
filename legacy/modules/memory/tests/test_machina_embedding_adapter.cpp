#include "memory/machina_embedding_adapter.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace simulacrum::memory;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: memory-machina-embedding-test <embedding-config>\n";
        return 2;
    }

    try {
        MachinaEmbeddingAdapter adapter;
        require(!adapter.ready(), "adapter must start not-ready");
        require(adapter.dimension() == 0, "not-ready adapter dimension must be zero");
        require(!adapter.initialize(std::string(argv[1]) + ".missing"),
                "missing Machina embedding config must fail initialization");
        require(!adapter.ready(), "failed initialization must leave adapter not-ready");

        if (!adapter.initialize(argv[1])) {
            std::cout << "SKIP: Machina embedding backend/model is unavailable\n";
            return 77;
        }
        require(adapter.ready(), "successful initialization must mark adapter ready");
        require(adapter.dimension() > 0, "initialized embedding dimension must be positive");

        const auto one = adapter.embed("Machina adapter smoke text");
        require(static_cast<int32_t>(one.size()) == adapter.dimension(),
                "single embedding dimension mismatch");
        const auto batch = adapter.embed_batch({"Machina batch one", "", "Machina batch two"});
        require(batch.size() == 3, "batch result count mismatch");
        require(static_cast<int32_t>(batch[0].size()) == adapter.dimension() &&
                batch[1].empty() &&
                static_cast<int32_t>(batch[2].size()) == adapter.dimension(),
                "batch embedding dimension mismatch");
        const auto identity = adapter.identity();
        require(identity.dimension == adapter.dimension(), "identity dimension mismatch");
        require(!identity.model_id.empty(), "Machina embedding identity must include model id");
        if (identity.normalize) {
            double norm = 0.0;
            for (float value : one) norm += static_cast<double>(value) * value;
            require(std::abs(std::sqrt(norm) - 1.0) < 1e-3,
                    "normalized embedding must have unit norm");
        }
        std::cout << "Machina-backed memory embedding adapter passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Machina embedding adapter test failed: " << error.what() << '\n';
        return 1;
    }
}
