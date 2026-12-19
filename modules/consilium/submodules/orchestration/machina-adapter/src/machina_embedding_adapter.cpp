#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <utility>

namespace simulacrum::consilium::runtime {
namespace {

bool ends_with_ci(const std::string& value, const std::string& suffix) {
    if (value.size() < suffix.size()) return false;
    const size_t offset = value.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(value[offset + i]);
        unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

machina::ModelConfig default_model_config(const std::string& path) {
    machina::ModelConfig config;
    config.modality = machina::Modality::Embedding;
    config.backend = "llama_cpp";
    config.path = path;
    config.context_length = 2048;
    machina::EmbeddingParams embedding;
    embedding.pooling = "auto";
    embedding.normalize = true;
    embedding.batch_size = 16;
    config.embedding = embedding;
    config.backend_options("llama_cpp")["n_batch"] = int64_t{512};
    config.backend_options("llama_cpp")["n_ubatch"] = int64_t{512};
    return config;
}

machina::MachinaConfig default_env_config(const machina::ModelConfig& model) {
    machina::MachinaConfig config;
    config.default_backends.embedding =
        model.backend.empty() || model.backend == "auto" ? "llama_cpp" : model.backend;
    config.batch_pool.enabled = true;
    config.batch_pool.embedding_batch_size = static_cast<uint32_t>(
        std::max<int32_t>(1, model.embedding_params().batch_size));
    config.batch_pool.embedding_cache_size = 256;
    return config;
}

machina::GenerateRequest embed_request(const std::string& text) {
    machina::GenerateRequest request;
    request.input = machina::TextInput{text, {}, {}};
    request.options.max_tokens = 0;
    return request;
}

} // namespace

struct MachinaEmbeddingAdapter::Impl {
    mutable std::shared_mutex mutex;
    std::mutex init_mutex;
    std::condition_variable_any calls_done;
    size_t active_calls = 0;
    std::vector<std::shared_ptr<machina::Machina>> deferred_shutdown;
    std::shared_ptr<machina::Machina> runtime;
    machina::ModelConfig model_config;
    int embedding_dimension = 0;
    std::string fingerprint;
    bool is_ready = false;
    bool owns_runtime = false;
    std::atomic<bool> probe_cancelled{false};

    static std::vector<const Impl*>& probing_on_this_thread() {
        static thread_local std::vector<const Impl*> probes;
        return probes;
    }

    static std::vector<const Impl*>& calling_on_this_thread() {
        static thread_local std::vector<const Impl*> calls;
        return calls;
    }

    struct Lease {
        Impl& owner;
        std::shared_ptr<machina::Machina> runtime;
        machina::ModelConfig config;

        explicit Lease(Impl& impl) : owner(impl) {
            std::unique_lock<std::shared_mutex> lock(owner.mutex);
            if (!owner.is_ready || !owner.runtime) return;
            config = owner.model_config;
            runtime = owner.runtime;
            calling_on_this_thread().push_back(&owner);
            ++owner.active_calls;
        }
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        ~Lease() {
            if (!runtime) return;
            auto& calls = calling_on_this_thread();
            calls.erase(std::find(calls.rbegin(), calls.rend(), &owner).base() - 1);
            std::vector<std::shared_ptr<machina::Machina>> deferred;
            {
                std::unique_lock<std::shared_mutex> lock(owner.mutex);
                if (--owner.active_calls == 0) {
                    deferred.swap(owner.deferred_shutdown);
                    owner.calls_done.notify_all();
                }
            }
            for (auto& old : deferred) old->shutdown();
        }
    };

    void reset() {
        std::shared_ptr<machina::Machina> old;
        {
            std::unique_lock<std::shared_mutex> lock(mutex);
            if (owns_runtime) old = std::move(runtime);
            runtime.reset();
            model_config = {};
            embedding_dimension = 0;
            fingerprint.clear();
            is_ready = false;
            owns_runtime = false;
            if (std::find(calling_on_this_thread().begin(), calling_on_this_thread().end(), this)
                    != calling_on_this_thread().end()) {
                // A Machina event callback may synchronously shut down its adapter.
                // Defer owned shutdown until the final lease exits instead of waiting on itself.
                if (old) deferred_shutdown.push_back(std::move(old));
                return;
            }
            calls_done.wait(lock, [this] { return active_calls == 0; });
        }
        if (old) old->shutdown();
    }

    bool probe_and_commit(std::shared_ptr<machina::Machina> candidate,
                          machina::ModelConfig config, bool owns) {
        if (!candidate) return false;
        if (config.modality == machina::Modality::Auto)
            config.modality = machina::Modality::Embedding;
        if (config.modality != machina::Modality::Embedding || config.path.empty()) return false;
        probe_cancelled.store(false, std::memory_order_relaxed);
        struct ProbeScope {
            Impl& owner;
            explicit ProbeScope(Impl& impl) : owner(impl) {
                probing_on_this_thread().push_back(&owner);
            }
            ~ProbeScope() { probing_on_this_thread().pop_back(); }
        };
        const auto result = [&] {
            ProbeScope scope(*this);
            return candidate->generate(
                machina::ConfigSource<machina::ModelConfig>(config), embed_request("probe"));
        }();
        if (probe_cancelled.load(std::memory_order_relaxed)) return false;
        const auto* embedding = result.ok() ? result.value.as_embedding() : nullptr;
        if (!embedding || embedding->values.empty() || embedding->dimension <= 0) return false;
        std::string identity = embedding->identity.to_string();
        if (identity.empty()) identity = config.path + "|dim=" + std::to_string(embedding->dimension);
        reset();
        std::unique_lock<std::shared_mutex> lock(mutex);
        runtime = std::move(candidate);
        model_config = std::move(config);
        embedding_dimension = embedding->dimension;
        fingerprint = std::move(identity);
        is_ready = true;
        owns_runtime = owns;
        return true;
    }
};

MachinaEmbeddingAdapter::MachinaEmbeddingAdapter() : impl_(std::make_unique<Impl>()) {}
MachinaEmbeddingAdapter::~MachinaEmbeddingAdapter() { shutdown(); }

void MachinaEmbeddingAdapter::shutdown() {
    if (!impl_) return;
    const auto& probes = Impl::probing_on_this_thread();
    if (std::find(probes.begin(), probes.end(), impl_.get()) != probes.end()) {
        // A synchronous probe event cannot acquire the init mutex held by its caller.
        impl_->probe_cancelled.store(true, std::memory_order_relaxed);
        return;
    }
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    impl_->reset();
}

bool MachinaEmbeddingAdapter::initialize(const std::string& source) {
    if (source.empty()) return false;
    std::error_code error;
    if (!std::filesystem::is_regular_file(source, error) || error) {
        std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
        impl_->reset();
        return false;
    }
    try {
        auto config = ends_with_ci(source, ".json")
            ? machina::load_model_config(source) : default_model_config(source);
        return initialize(config, default_env_config(config));
    } catch (...) {
        std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
        impl_->reset();
        return false;
    }
}

bool MachinaEmbeddingAdapter::initialize(const machina::ModelConfig& config,
                                         const machina::MachinaConfig& env) {
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    try {
        auto runtime = std::make_shared<machina::Machina>();
        runtime->configure(machina::ConfigSource<machina::MachinaConfig>(env));
        if (!impl_->probe_and_commit(runtime, config, true)) {
            runtime->shutdown();
            impl_->reset();
            return false;
        }
        return true;
    } catch (...) {
        impl_->reset();
        return false;
    }
}

bool MachinaEmbeddingAdapter::initialize_shared(std::shared_ptr<machina::Machina> runtime,
                                                const machina::ModelConfig& config) {
    std::lock_guard<std::mutex> init_lock(impl_->init_mutex);
    try {
        if (impl_->probe_and_commit(std::move(runtime), config, false)) return true;
    } catch (...) {
        // A shared runtime remains owned by its caller; only clear adapter state.
    }
    impl_->reset();
    return false;
}

bool MachinaEmbeddingAdapter::ready() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready;
}
int MachinaEmbeddingAdapter::dimension() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready ? impl_->embedding_dimension : 0;
}
std::string MachinaEmbeddingAdapter::identity_fingerprint() const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->is_ready ? impl_->fingerprint : std::string{};
}

std::vector<float> MachinaEmbeddingAdapter::embed(const std::string& text) {
    if (text.empty()) return {};
    Impl::Lease lease(*impl_);
    if (!lease.runtime) return {};
    const auto result = lease.runtime->generate(
        machina::ConfigSource<machina::ModelConfig>(std::move(lease.config)), embed_request(text));
    if (!result.ok()) return {};
    const auto* embedding = result.value.as_embedding();
    return embedding ? embedding->values : std::vector<float>{};
}

std::vector<std::vector<float>> MachinaEmbeddingAdapter::embed_batch(
        const std::vector<std::string>& texts) {
    if (texts.empty()) return {};
    Impl::Lease lease(*impl_);
    if (!lease.runtime) return {};
    std::vector<machina::GenerateRequest> requests;
    std::vector<size_t> original_indices;
    requests.reserve(texts.size());
    original_indices.reserve(texts.size());
    for (size_t i = 0; i < texts.size(); ++i) {
        if (!texts[i].empty()) {
            requests.push_back(embed_request(texts[i]));
            original_indices.push_back(i);
        }
    }
    std::vector<std::vector<float>> output(texts.size());
    if (requests.empty()) return output;
    const auto batch = lease.runtime->generate_batch(
        machina::ConfigSource<machina::ModelConfig>(std::move(lease.config)), requests);
    if (!batch.ok()) return output;
    for (const auto& item : batch.value.items) {
        if (!item.ok() || item.input_index >= original_indices.size()) continue;
        const auto* embedding = item.result.as_embedding();
        if (embedding) output[original_indices[item.input_index]] = embedding->values;
    }
    return output;
}

} // namespace simulacrum::consilium::runtime
