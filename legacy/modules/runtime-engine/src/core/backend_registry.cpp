// modules/runtime-engine/src/core/backend_registry.cpp
#include "core/backend_registry.hpp"

#ifdef RUNTIME_ENGINE_HAS_LLAMA_CPP
#include "backends/llama_cpp/llama_backend_provider.hpp"
#endif

#ifdef RUNTIME_ENGINE_HAS_OPEN_RKNPU2
#include "backends/open_rknpu2/open_rknpu2_backend_provider.hpp"
#endif

#ifdef RUNTIME_ENGINE_HAS_SHERPA_ONNX
#include "backends/sherpa_onnx/sherpa_backend_provider.hpp"
#endif

#include <algorithm>

namespace simulacrum::engine {

void BackendRegistry::register_builtin_providers() {
#ifdef RUNTIME_ENGINE_HAS_LLAMA_CPP
    register_provider(std::make_shared<LlamaBackendProvider>());
#endif
#ifdef RUNTIME_ENGINE_HAS_OPEN_RKNPU2
    register_provider(std::make_shared<OpenRknpu2BackendProvider>());
#endif
#ifdef RUNTIME_ENGINE_HAS_SHERPA_ONNX
    register_provider(std::make_shared<SherpaBackendProvider>());
#endif
}

void BackendRegistry::register_provider(std::shared_ptr<IBackendProvider> provider) {
    if (!provider) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string key = provider->name();
    providers_[key] = ProviderEntry{std::move(provider), false};
}

std::string BackendRegistry::resolve_backend_name(ModelModality modality,
                                                  const std::string& requested,
                                                  const EngineConfig& cfg) {
    if (!requested.empty() && requested != "auto") return requested;
    switch (modality) {
        case ModelModality::Llm:       return cfg.default_backends.llm;
        case ModelModality::Embedding: return cfg.default_backends.embedding;
        case ModelModality::Stt:       return cfg.default_backends.stt;
        case ModelModality::Tts:       return cfg.default_backends.tts;
    }
    return "llama_cpp";
}

void BackendRegistry::update_config(const EngineConfig& cfg) {
    std::vector<std::shared_ptr<IBackendProvider>> active;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : providers_) {
            if (kv.second.initialized && kv.second.provider) active.push_back(kv.second.provider);
        }
    }
    for (auto& p : active) p->update_config(cfg);
}

Result<std::shared_ptr<IBackendProvider>> BackendRegistry::resolve(
    ModelModality modality,
    const std::string& requested_backend,
    const EngineConfig& cfg) {

    const std::string name = resolve_backend_name(modality, requested_backend, cfg);

    std::shared_ptr<IBackendProvider> provider;
    bool needs_init = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = providers_.find(name);
        if (it == providers_.end() || !it->second.provider) {
            return Result<std::shared_ptr<IBackendProvider>>::error(
                OperationStatus::ErrorBackendNotAvailable,
                "Backend '" + name + "' tidak tersedia / tidak diaktifkan saat kompilasi");
        }
        if (!it->second.provider->capabilities().supports(modality)) {
            return Result<std::shared_ptr<IBackendProvider>>::error(
                OperationStatus::ErrorUnsupportedModality,
                "Backend '" + name + "' tidak mendukung modality '" + modality_name(modality) + "'");
        }
        provider = it->second.provider;
        needs_init = !it->second.initialized;
    }

    if (needs_init) {
        std::string err;
        const auto st = provider->initialize(cfg, err);
        if (st != OperationStatus::Success) {
            return Result<std::shared_ptr<IBackendProvider>>::error(
                st, err.empty() ? ("Gagal inisialisasi backend '" + name + "'") : err);
        }
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = providers_.find(name);
        if (it != providers_.end()) it->second.initialized = true;
    }

    return Result<std::shared_ptr<IBackendProvider>>::success(std::move(provider));
}

void BackendRegistry::enforce_model_quota(
    const std::unordered_set<std::string>& protected_keys,
    uint32_t max_loaded_models) {

    if (max_loaded_models == 0) return;

    std::lock_guard<std::mutex> evict_lock(evict_mutex_);

    std::vector<std::shared_ptr<IBackendProvider>> list;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : providers_) {
            if (kv.second.initialized && kv.second.provider) list.push_back(kv.second.provider);
        }
    }

    struct AggregatedModel {
        std::string model_key;
        bool in_use = false;
        std::chrono::steady_clock::time_point last_used{};
        std::vector<std::shared_ptr<IBackendProvider>> holders;
    };

    std::unordered_map<std::string, AggregatedModel> by_key;
    for (const auto& prov : list) {
        for (const auto& info : prov->resident_models()) {
            auto& agg = by_key[info.model_key];
            if (agg.model_key.empty()) {
                agg.model_key = info.model_key;
                agg.last_used = info.last_used;
            } else if (info.last_used > agg.last_used) {
                agg.last_used = info.last_used;
            }
            agg.in_use = agg.in_use || info.in_use;
            agg.holders.push_back(prov);
        }
    }

    std::vector<AggregatedModel*> evictable;
    for (auto& kv : by_key) {
        if (protected_keys.count(kv.first) > 0) continue;
        if (kv.second.in_use) continue;
        evictable.push_back(&kv.second);
    }

    const size_t allowed_idle_other =
        (max_loaded_models > protected_keys.size())
            ? (static_cast<size_t>(max_loaded_models) - protected_keys.size())
            : 0;

    if (evictable.size() <= allowed_idle_other) return;

    std::sort(evictable.begin(), evictable.end(),
              [](const AggregatedModel* a, const AggregatedModel* b) {
                  return a->last_used < b->last_used;
              });

    const size_t to_evict = evictable.size() - allowed_idle_other;
    for (size_t i = 0; i < to_evict; ++i) {
        const auto* victim = evictable[i];
        for (const auto& prov : victim->holders) {
            prov->evict_idle_model(victim->model_key);
        }
    }
}

std::vector<ResidentModelInfo> BackendRegistry::all_resident_models() const {
    std::vector<std::shared_ptr<IBackendProvider>> list;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : providers_) {
            if (kv.second.initialized && kv.second.provider) list.push_back(kv.second.provider);
        }
    }
    std::vector<ResidentModelInfo> out;
    for (const auto& p : list) {
        auto r = p->resident_models();
        out.insert(out.end(), r.begin(), r.end());
    }
    return out;
}

std::vector<std::shared_ptr<IBackendProvider>> BackendRegistry::providers_for(ModelModality modality) const {
    std::vector<std::shared_ptr<IBackendProvider>> out;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& kv : providers_) {
        if (kv.second.initialized && kv.second.provider &&
            kv.second.provider->capabilities().supports(modality)) {
            out.push_back(kv.second.provider);
        }
    }
    return out;
}

void BackendRegistry::shutdown_all() {
    std::unordered_map<std::string, ProviderEntry> copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        copy = std::move(providers_);
        providers_.clear();
    }
    for (auto& kv : copy) {
        if (kv.second.initialized && kv.second.provider) kv.second.provider->shutdown();
    }
}

} // namespace simulacrum::engine
