#include "memoria/runtime/machina_embedding_adapter.hpp"

#include "machina/config.hpp"
#include "machina/machina.hpp"

#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <utility>

namespace simulacrum::memoria {
namespace {

machina::MachinaConfig make_runtime_config(const machina::ModelConfig& source) {
    machina::MachinaConfig config;
    config.default_backends.embedding = source.backend == "auto" ? "llama_cpp" : source.backend;
    config.batch_pool.enabled = true;
    config.batch_pool.embedding_batch_size =
        static_cast<uint32_t>(source.embedding_params().batch_size);
    return config;
}

machina::GenerateRequest make_request(const std::string& text) {
    machina::GenerateRequest request;
    request.input = machina::TextInput{text, {}, {}};
    request.options.max_tokens = 0;
    return request;
}

EmbeddingIdentityInfo convert_identity(const machina::EmbeddingOutput& output) {
    EmbeddingIdentityInfo identity;
    identity.model_id = output.identity.model_id;
    identity.model_version = output.identity.model_version;
    identity.dimension = output.identity.dimension > 0 ? output.identity.dimension : output.dimension;
    identity.pooling = machina::pooling_name(output.identity.pooling);
    identity.normalize = output.identity.normalize;
    identity.preprocessing_version = output.identity.preprocessing_version;
    return identity;
}

} // namespace

struct MachinaEmbeddingAdapter::Impl {
    mutable std::shared_mutex mutex;
    std::mutex init_mutex;
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig model_config;
    EmbeddingIdentityInfo identity;
    bool is_ready = false;
};

MachinaEmbeddingAdapter::MachinaEmbeddingAdapter() : impl_(std::make_unique<Impl>()) {}
MachinaEmbeddingAdapter::~MachinaEmbeddingAdapter() = default;

bool MachinaEmbeddingAdapter::initialize(const std::string& config_path) {
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    try {
        auto model_config = machina::load_model_config(config_path);
        if (model_config.modality != machina::Modality::Embedding)
            throw std::runtime_error("Machina model config must have modality 'embedding'");
        auto runtime = std::make_shared<machina::Machina>();
        runtime->configure(machina::ConfigSource<machina::MachinaConfig>(make_runtime_config(model_config)));
        auto probe = runtime->generate(machina::ConfigSource<machina::ModelConfig>(model_config), make_request("probe"));
        const auto* embedding = probe.ok() ? probe.value.as_embedding() : nullptr;
        if (!embedding || embedding->values.empty() || embedding->dimension <= 0) {
            std::unique_lock<std::shared_mutex> lock(impl_->mutex);
            impl_->runtime.reset();
            impl_->model_config = {};
            impl_->identity = {};
            impl_->is_ready = false;
            return false;
        }

        auto identity = convert_identity(*embedding);
        std::unique_lock<std::shared_mutex> lock(impl_->mutex);
        impl_->runtime = std::move(runtime);
        impl_->model_config = std::move(model_config);
        impl_->identity = std::move(identity);
        impl_->is_ready = true;
        return true;
    } catch (...) {
        std::unique_lock<std::shared_mutex> lock(impl_->mutex);
        impl_->runtime.reset();
        impl_->model_config = {};
        impl_->identity = {};
        impl_->is_ready = false;
        return false;
    }
}

bool MachinaEmbeddingAdapter::ready() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready;
}

int32_t MachinaEmbeddingAdapter::dimension() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready ? impl_->identity.dimension : 0;
}

EmbeddingIdentityInfo MachinaEmbeddingAdapter::identity() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready ? impl_->identity : EmbeddingIdentityInfo{};
}

std::vector<float> MachinaEmbeddingAdapter::embed(const std::string& raw_text) {
    if (raw_text.empty()) return {};
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig config;
    {
        std::shared_lock<std::shared_mutex> lock(impl_->mutex);
        if (!impl_->is_ready) return {};
        runtime = impl_->runtime;
        config = impl_->model_config;
    }
    auto result = runtime->generate(machina::ConfigSource<machina::ModelConfig>(std::move(config)), make_request(raw_text));
    if (!result.ok()) return {};
    const auto* embedding = result.value.as_embedding();
    return embedding ? embedding->values : std::vector<float>{};
}

std::vector<std::vector<float>> MachinaEmbeddingAdapter::embed_batch(const std::vector<std::string>& texts) {
    if (texts.empty()) return {};
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig config;
    {
        std::shared_lock<std::shared_mutex> lock(impl_->mutex);
        if (!impl_->is_ready) return {};
        runtime = impl_->runtime;
        config = impl_->model_config;
    }

    std::vector<machina::GenerateRequest> requests;
    requests.reserve(texts.size());
    for (const auto& text : texts) requests.push_back(make_request(text));
    auto result = runtime->generate_batch(machina::ConfigSource<machina::ModelConfig>(std::move(config)), requests);
    if (!result.ok()) return {};

    std::vector<std::vector<float>> embeddings(texts.size());
    for (const auto& item : result.value.items) {
        if (!item.ok() || item.input_index >= embeddings.size()) continue;
        const auto* embedding = item.result.as_embedding();
        if (embedding) embeddings[item.input_index] = embedding->values;
    }
    return embeddings;
}

} // namespace simulacrum::memoria
