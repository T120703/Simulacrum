// modules/runtime-engine/src/core/backend_registry.hpp
#pragma once

#include "core/backend_interface.hpp"
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace simulacrum::engine {

class BackendRegistry {
public:
    BackendRegistry() = default;
    ~BackendRegistry() { shutdown_all(); }

    BackendRegistry(const BackendRegistry&) = delete;
    BackendRegistry& operator=(const BackendRegistry&) = delete;

    void register_builtin_providers();
    void register_provider(std::shared_ptr<IBackendProvider> provider);

    void update_config(const EngineConfig& cfg);
    void shutdown_all();

    Result<std::shared_ptr<IBackendProvider>> resolve(
        ModelModality modality,
        const std::string& requested_backend,
        const EngineConfig& cfg);

    // Global LRU eviction lintas semua provider.
    void enforce_model_quota(const std::unordered_set<std::string>& protected_keys,
                             uint32_t max_loaded_models);

    std::vector<ResidentModelInfo> all_resident_models() const;
    std::vector<std::shared_ptr<IBackendProvider>> providers_for(ModelModality modality) const;

private:
    static std::string resolve_backend_name(ModelModality modality,
                                            const std::string& requested,
                                            const EngineConfig& cfg);

    struct ProviderEntry {
        std::shared_ptr<IBackendProvider> provider;
        bool initialized = false;
    };

    mutable std::mutex mutex_;
    std::mutex evict_mutex_;
    std::unordered_map<std::string, ProviderEntry> providers_;
};

} // namespace simulacrum::engine
