#pragma once
#include "intent-recognizer/embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"
#include "runtime-engine/embedding_identity.hpp"

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace simulacrum::intent {

// Adapter ke runtime-engine. MEMINJAM Runtime (non-owning) — aplikasi yang
// memiliki instance Runtime dan bertanggung jawab atas lifecycle-nya.
//
// Thread-safety: initialize() dilindungi mutex; setelah ready(), embed()
// aman dipanggil concurrent (Runtime mengantre secara internal).
class RuntimeEmbeddingAdapter : public EmbeddingAdapter {
public:
    explicit RuntimeEmbeddingAdapter(engine::Runtime& runtime);

    bool initialize(const std::string& embedding_config_path) override;
    bool ready() const override;
    int  dimension() const override;
    std::string identity_fingerprint() const override;

    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;

private:
    engine::Runtime*          runtime_;
    std::string               config_path_;
    engine::EmbeddingIdentity identity_;
    std::atomic<bool>         ready_{false};
    std::mutex                init_mutex_;
    mutable std::shared_mutex rw_mutex_;
};

} // namespace simulacrum::intent