#pragma once

#include "machina/config.hpp"
#include "machina/status.hpp"
#include "primitive/driver_spi.hpp"
#include "primitive/file_utils.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace simulacrum::machina {

struct ResidentModelInfo {
    std::string canonical_model_key;
    std::string backend_name;
    Modality modality = Modality::Auto;
    bool in_use = false;
    std::chrono::steady_clock::time_point last_used{};
};

struct ModelEntry {
    std::string instance_key;
    std::string canonical_model_key;
    std::string backend_name;
    Modality modality = Modality::Auto;
    std::mutex load_mutex;
    std::mutex exec_mutex;
    std::unique_ptr<IModelInstance> instance;
    ModelConfig loaded_config;
    std::atomic<int32_t> active_users{0};
    std::atomic<int64_t> last_used_ns{0};
    std::mutex cache_mutex;
    std::list<std::pair<std::string, std::vector<float>>> lru_list;
    std::unordered_map<std::string, std::list<std::pair<std::string, std::vector<float>>>::iterator> lru_map;

    ModelEntry() { touch(); }
    void touch() noexcept {
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        last_used_ns.store(ns, std::memory_order_relaxed);
    }
    std::chrono::steady_clock::time_point last_used() const noexcept {
        return std::chrono::steady_clock::time_point(std::chrono::nanoseconds(last_used_ns.load(std::memory_order_relaxed)));
    }
    bool is_in_use() const noexcept { return active_users.load(std::memory_order_acquire) > 0; }
    bool try_cache_get(const std::string& key, std::vector<float>& out) {
        std::lock_guard<std::mutex> lock(cache_mutex);
        const auto it = lru_map.find(key);
        if (it == lru_map.end()) return false;
        lru_list.splice(lru_list.begin(), lru_list, it->second);
        out = it->second->second;
        return true;
    }
    void cache_put(const std::string& key, const std::vector<float>& value, size_t capacity) {
        if (capacity == 0) return;
        std::lock_guard<std::mutex> lock(cache_mutex);
        const auto it = lru_map.find(key);
        if (it != lru_map.end()) {
            it->second->second = value;
            lru_list.splice(lru_list.begin(), lru_list, it->second);
            return;
        }
        while (lru_list.size() >= capacity) {
            lru_map.erase(lru_list.back().first);
            lru_list.pop_back();
        }
        lru_list.emplace_front(key, value);
        lru_map[key] = lru_list.begin();
    }
    void clear_cache() {
        std::lock_guard<std::mutex> lock(cache_mutex);
        lru_list.clear();
        lru_map.clear();
    }
};

class ModelLease {
public:
    ModelLease() = default;
    explicit ModelLease(std::shared_ptr<ModelEntry> entry, bool already_retained = false)
        : entry_(std::move(entry)) {
        if (entry_ && !already_retained) entry_->active_users.fetch_add(1, std::memory_order_acq_rel);
    }
    ~ModelLease() { release(); }
    ModelLease(const ModelLease&) = delete;
    ModelLease& operator=(const ModelLease&) = delete;
    ModelLease(ModelLease&& other) noexcept : entry_(std::move(other.entry_)) {}
    ModelLease& operator=(ModelLease&& other) noexcept {
        if (this != &other) { release(); entry_ = std::move(other.entry_); }
        return *this;
    }
    void release() noexcept {
        if (entry_) {
            entry_->touch();
            entry_->active_users.fetch_sub(1, std::memory_order_acq_rel);
            entry_.reset();
        }
    }
    ModelEntry* get() const noexcept { return entry_.get(); }
    ModelEntry* operator->() const noexcept { return entry_.get(); }
    ModelEntry& operator*() const noexcept { return *entry_; }
    explicit operator bool() const noexcept { return static_cast<bool>(entry_); }
private:
    std::shared_ptr<ModelEntry> entry_;
};

class ModelPool {
public:
    ModelPool() = default;
    ~ModelPool() { shutdown(); }
    ModelPool(const ModelPool&) = delete;
    ModelPool& operator=(const ModelPool&) = delete;

    static std::string make_instance_key(const std::string& backend, const ModelConfig& cfg) {
        const std::string canonical = utils::canonical_model_key(cfg.path);
        const uint64_t options_hash = utils::hash_option_map(cfg.backend_options(backend).raw());
        std::ostringstream out;
        out << backend << '|' << modality_name(cfg.modality) << '|' << canonical << '|'
            << cfg.threads << '|' << cfg.context_length << '|' << cfg.persistent_cache << '|'
            << std::hex << options_hash;
        if (cfg.modality == Modality::Embedding) {
            const auto& p = cfg.embedding_params();
            out << "|emb:" << p.pooling << ':' << p.dimensions << ':' << p.batch_size << ':' << p.normalize;
        } else if (cfg.modality == Modality::Stt) {
            const auto& p = cfg.stt_params();
            out << "|stt:" << p.language << ':' << p.task << ':' << p.decoding_method << ':' << p.max_active_paths
                << ':' << p.enable_vad << ':' << p.vad_threshold;
        } else if (cfg.modality == Modality::Tts) {
            const auto& p = cfg.tts_params();
            out << "|tts:" << p.default_speaker_id << ':' << p.default_speed;
        }
        return out.str();
    }

    Result<ModelLease> acquire(IBackendDriver& driver, const ModelConfig& cfg, const MachinaConfig& env_cfg) {
        const std::string backend = driver.name();
        const std::string canonical = utils::canonical_model_key(cfg.path);
        const std::string key = make_instance_key(backend, cfg);
        const OptionView opts = cfg.backend_options(backend);
        std::string validation_error;
        const OperationStatus validation = driver.validate_model_options(cfg.modality, opts, validation_error);
        if (validation != OperationStatus::Success)
            return Result<ModelLease>::error(validation, validation_error.empty() ? "Invalid backend model options" : validation_error);

        ModelLease lease;
        {
            std::lock_guard<std::mutex> lock(registry_mutex_);
            if (shutting_down_) return Result<ModelLease>::error(OperationStatus::ErrorShutdown, "ModelPool is shutting down");
            auto it = entries_.find(key);
            std::shared_ptr<ModelEntry> entry;
            if (it == entries_.end()) {
                entry = std::make_shared<ModelEntry>();
                entry->instance_key = key;
                entry->canonical_model_key = canonical;
                entry->backend_name = backend;
                entry->modality = cfg.modality;
                entries_.emplace(key, entry);
            } else {
                entry = it->second;
            }
            // Retain under registry lock: eviction cannot observe a zero-user window.
            entry->active_users.fetch_add(1, std::memory_order_acq_rel);
            lease = ModelLease(std::move(entry), true);
        }
        OperationStatus load_status = OperationStatus::Success;
        std::string load_error;
        {
            std::lock_guard<std::mutex> load_lock(lease->load_mutex);
            if (!lease->instance) {
                auto loaded = driver.load_model(cfg, opts, env_cfg);
                if (!loaded || !loaded.value) {
                    load_status = loaded.status == OperationStatus::Success
                        ? OperationStatus::ErrorModelLoadFailed : loaded.status;
                    load_error = loaded.error_message.empty()
                        ? "Backend returned no model instance" : loaded.error_message;
                } else {
                    lease->instance = std::move(loaded.value);
                    lease->loaded_config = cfg;
                    lease->clear_cache();
                }
            }
        }
        if (load_status != OperationStatus::Success) {
            lease.release();
            prune_unloaded_entry(key);
            return Result<ModelLease>::error(load_status, load_error);
        }
        lease->touch();
        return Result<ModelLease>::success(std::move(lease));
    }

    std::vector<ResidentModelInfo> resident_models() const {
        std::lock_guard<std::mutex> lock(registry_mutex_);
        std::vector<ResidentModelInfo> out;
        out.reserve(entries_.size());
        for (const auto& pair : entries_) {
            const auto& entry = pair.second;
            if (entry) out.push_back({entry->canonical_model_key, entry->backend_name,
                entry->modality, entry->is_in_use(), entry->last_used()});
        }
        return out;
    }

    void evict_idle_model(const std::string& canonical) {
        std::vector<std::shared_ptr<ModelEntry>> victims;
        {
            std::lock_guard<std::mutex> lock(registry_mutex_);
            for (auto it = entries_.begin(); it != entries_.end();) {
                auto& entry = it->second;
                if (entry && entry->canonical_model_key == canonical && !entry->is_in_use() && entry.use_count() == 1) {
                    victims.push_back(std::move(entry));
                    it = entries_.erase(it);
                } else ++it;
            }
        }
        victims.clear();
    }

    void enforce_quota(const std::unordered_set<std::string>& protected_keys, uint32_t maximum) {
        if (maximum == 0) return;
        struct Aggregate { std::string key; bool in_use = false; std::chrono::steady_clock::time_point last{}; };
        std::vector<std::string> evictions;
        {
            std::lock_guard<std::mutex> lock(registry_mutex_);
            std::unordered_map<std::string, Aggregate> grouped;
            for (const auto& pair : entries_) {
                const auto& entry = pair.second;
                if (!entry) continue;
                auto& aggregate = grouped[entry->canonical_model_key];
                if (aggregate.key.empty() || entry->last_used() > aggregate.last) {
                    aggregate.key = entry->canonical_model_key;
                    aggregate.last = entry->last_used();
                }
                aggregate.in_use = aggregate.in_use || entry->is_in_use();
            }
            size_t non_evictable = 0;
            size_t pending_admissions = 0;
            std::vector<Aggregate*> candidates;
            for (auto& pair : grouped) {
                if (protected_keys.count(pair.first) || pair.second.in_use) {
                    ++non_evictable;
                    continue;
                }
                candidates.push_back(&pair.second);
            }
            for (const auto& key : protected_keys)
                if (grouped.count(key) == 0) ++pending_admissions;
            const size_t reserved = non_evictable + pending_admissions;
            const size_t limit = maximum > reserved ? maximum - reserved : 0;
            if (candidates.size() <= limit) return;
            std::sort(candidates.begin(), candidates.end(), [](const Aggregate* a, const Aggregate* b) { return a->last < b->last; });
            for (size_t i = 0; i < candidates.size() - limit; ++i) evictions.push_back(candidates[i]->key);
        }
        for (const auto& key : evictions) evict_idle_model(key);
    }

    void reset_session(const std::string& id) {
        reset_leased(lease_all_loaded(), [&id](IModelInstance& instance) { instance.reset_session(id); });
    }
    void reset_session(const std::string& path, const std::string& id) {
        reset_leased(lease_matching(utils::canonical_model_key(path)), [&id](IModelInstance& instance) { instance.reset_session(id); });
    }
    void reset_all_sessions(const std::string& path) {
        reset_leased(lease_matching(utils::canonical_model_key(path)), [](IModelInstance& instance) { instance.reset_all_sessions(); });
    }

    void shutdown() {
        std::vector<std::shared_ptr<ModelEntry>> detached;
        {
            std::lock_guard<std::mutex> lock(registry_mutex_);
            shutting_down_ = true;
            detached.reserve(entries_.size());
            for (auto& pair : entries_) detached.push_back(std::move(pair.second));
            entries_.clear();
        }
        for (const auto& entry : detached) {
            if (!entry) continue;
            std::lock_guard<std::mutex> load_lock(entry->load_mutex);
            if (!entry->is_in_use()) entry->instance.reset();
        }
        // Entries with outstanding leases remain alive and are destroyed after their final lease.
        detached.clear();
    }

private:
    template <typename Fn>
    static void reset_leased(std::vector<ModelLease> leases, Fn fn) {
        for (auto& lease : leases) {
            std::lock_guard<std::mutex> lock(lease->exec_mutex);
            if (lease->instance) fn(*lease->instance);
        }
    }
    void prune_unloaded_entry(const std::string& key) {
        std::shared_ptr<ModelEntry> doomed;
        {
            std::lock_guard<std::mutex> lock(registry_mutex_);
            auto it = entries_.find(key);
            if (it != entries_.end() && it->second && !it->second->is_in_use() && it->second.use_count() == 1) {
                std::unique_lock<std::mutex> load_lock(it->second->load_mutex, std::try_to_lock);
                if (load_lock.owns_lock() && !it->second->instance) {
                    doomed = std::move(it->second);
                    entries_.erase(it);
                }
            }
        }
        doomed.reset();
    }
    std::vector<ModelLease> lease_all_loaded() {
        std::vector<ModelLease> out;
        std::lock_guard<std::mutex> lock(registry_mutex_);
        out.reserve(entries_.size());
        for (const auto& pair : entries_) if (pair.second) {
            pair.second->active_users.fetch_add(1, std::memory_order_acq_rel);
            out.emplace_back(pair.second, true);
        }
        return out;
    }
    std::vector<ModelLease> lease_matching(const std::string& canonical) {
        std::vector<ModelLease> out;
        std::lock_guard<std::mutex> lock(registry_mutex_);
        for (const auto& pair : entries_) if (pair.second && pair.second->canonical_model_key == canonical) {
            pair.second->active_users.fetch_add(1, std::memory_order_acq_rel);
            out.emplace_back(pair.second, true);
        }
        return out;
    }
    mutable std::mutex registry_mutex_;
    bool shutting_down_ = false;
    std::unordered_map<std::string, std::shared_ptr<ModelEntry>> entries_;
};

} // namespace simulacrum::machina