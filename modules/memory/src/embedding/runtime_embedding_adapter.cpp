#include "memory/runtime_embedding_adapter.hpp"

namespace simulacrum::memory {

RuntimeEmbeddingAdapter::RuntimeEmbeddingAdapter(engine::Runtime& runtime)
    : runtime_(&runtime) {}

bool RuntimeEmbeddingAdapter::initialize(const std::string& embedding_config_path) {
    std::lock_guard<std::mutex> init_lock(init_mutex_);

    auto probe = runtime_->embed(embedding_config_path, std::string("probe"));
    if (!probe || probe.value.dimension <= 0) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        ready_.store(false, std::memory_order_release);
        config_path_.clear();
        identity_ = {};
        return false;
    }

    EmbeddingIdentityInfo info;
    info.model_id              = probe.value.identity.model_id;
    info.model_version         = probe.value.identity.model_version;
    info.dimension             = probe.value.identity.dimension;
    info.pooling               = engine::pooling_name(probe.value.identity.pooling);
    info.normalize             = probe.value.identity.normalize;
    info.preprocessing_version = probe.value.identity.preprocessing_version;

    {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        config_path_ = embedding_config_path;
        identity_    = std::move(info);
        ready_.store(true, std::memory_order_release);
    }
    return true;
}

bool RuntimeEmbeddingAdapter::ready() const {
    return ready_.load(std::memory_order_acquire);
}

int32_t RuntimeEmbeddingAdapter::dimension() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return ready() ? identity_.dimension : 0;
}

EmbeddingIdentityInfo RuntimeEmbeddingAdapter::identity() const {
    std::shared_lock<std::shared_mutex> lock(rw_mutex_);
    return ready() ? identity_ : EmbeddingIdentityInfo{};
}

std::vector<float> RuntimeEmbeddingAdapter::embed(const std::string& text) {
    if (text.empty()) return {};
    std::string cfg;
    {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!ready_.load(std::memory_order_acquire)) return {};
        cfg = config_path_;
    }
    auto res = runtime_->embed(cfg, text);
    if (!res) return {};
    return std::move(res.value.values);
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
        engine::EmbeddingRequest item;
        item.text = t;
        req.requests.push_back(std::move(item));
    }

    auto res = runtime_->embed_batch(cfg, req);
    if (!res) return {};

    std::vector<std::vector<float>> out(texts.size());
    for (const auto& item : res.value.items) {
        if (item.ok() && item.input_index < out.size()) {
            out[item.input_index] = item.embedding.values;
        }
    }
    return out;
}

} // namespace simulacrum::memory
