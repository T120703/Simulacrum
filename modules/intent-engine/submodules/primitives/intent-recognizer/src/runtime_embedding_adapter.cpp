#include "intent-recognizer/runtime_embedding_adapter.hpp"

namespace simulacrum::intent {

RuntimeEmbeddingAdapter::RuntimeEmbeddingAdapter(engine::Runtime& runtime)
    : runtime_(&runtime) {}

bool RuntimeEmbeddingAdapter::initialize(const std::string& embedding_config_path) {
    std::lock_guard<std::mutex> init_lock(init_mutex_);

    // Probe sekali: validasi config + model, ambil identitas embedding.
    // Teks plain (tanpa prompt template) agar fingerprint preprocessing stabil.
    auto probe = runtime_->embed(embedding_config_path, std::string("probe"));
    if (!probe) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        ready_.store(false, std::memory_order_release);
        config_path_.clear();
        identity_ = {};
        return false;
    }

    {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        config_path_ = embedding_config_path;
        identity_    = probe.value.identity;
        ready_.store(true, std::memory_order_release);
    }
    return true;
}

bool RuntimeEmbeddingAdapter::ready() const {
    return ready_.load(std::memory_order_acquire);
}

int RuntimeEmbeddingAdapter::dimension() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return ready() ? identity_.dimension : 0;
}

std::string RuntimeEmbeddingAdapter::identity_fingerprint() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return ready() ? identity_.to_string() : std::string();
}

std::vector<float> RuntimeEmbeddingAdapter::embed(const std::string& text) {
    if (text.empty()) return {};
    std::string cfg;
    {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!ready_.load(std::memory_order_acquire)) return {};
        cfg = config_path_;
    }
    auto r = runtime_->embed(cfg, text);
    if (!r) return {};
    return std::move(r.value.values);
}

std::vector<std::vector<float>> RuntimeEmbeddingAdapter::embed_batch(
        const std::vector<std::string>& texts) {
    if (texts.empty()) return {};
    std::string cfg;
    {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!ready_.load(std::memory_order_acquire)) return {};
        cfg = config_path_;
    }

    engine::BatchEmbeddingRequest req;
    req.requests.reserve(texts.size());
    for (const auto& t : texts) {
        engine::EmbeddingRequest r;
        r.text = t;
        req.requests.push_back(std::move(r));
    }

    auto result = runtime_->embed_batch(cfg, req);
    if (!result) return {};

    std::vector<std::vector<float>> out(texts.size());
    for (const auto& item : result.value.items) {
        if (item.ok() && item.input_index < out.size()) {
            out[item.input_index] = item.embedding.values;
        }
    }
    return out;
}

} // namespace simulacrum::intent