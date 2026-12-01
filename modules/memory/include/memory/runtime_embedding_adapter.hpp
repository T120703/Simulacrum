#pragma once

#include "memory/embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace simulacrum::memory {

// Adapter embedding bawaan yang meminjam simulacrum::engine::Runtime (non-owning).
class RuntimeEmbeddingAdapter : public MemoryEmbeddingAdapter {
public:
    explicit RuntimeEmbeddingAdapter(engine::Runtime& runtime);

    bool initialize(const std::string& embedding_config_path) override;
    bool ready() const override;
    int32_t dimension() const override;
    EmbeddingIdentityInfo identity() const override;

    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;

private:
    engine::Runtime*          runtime_;
    std::string               config_path_;
    EmbeddingIdentityInfo     identity_;
    std::atomic<bool>         ready_{false};
    std::mutex                init_mutex_;
    mutable std::shared_mutex rw_mutex_;
};

} // namespace simulacrum::memory
