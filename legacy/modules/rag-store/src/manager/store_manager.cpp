#include "rag-store/store_manager.hpp"
#include "common/math_utils.hpp"
#include "common/path_utils.hpp"
#include "manager/active_store_entry.hpp"
#include "manager/ram_estimator.hpp"
#include "manager/store_lease_impl.hpp"

#include <sqlite3.h>

#include <atomic>
#include <filesystem>
#include <limits>
#include <list>
#include <mutex>
#include <unordered_map>

namespace simulacrum::rag {

// ================= RagStoreManager =================

class RagStoreManager::Impl {
public:
    ~Impl() { shutdown(); }

    Result<void> configure(const ManagerConfig& config) {
        if (config.max_total_ram_bytes == 0) {
            return Result<void>::error(StoreStatus::ErrorInvalidConfig,
                                       "max_total_ram_bytes must be > 0");
        }
        std::lock_guard<std::mutex> lock(mutex_);
        cfg_ = config;
        is_shutdown_ = false;
        return Result<void>::success();
    }

    static Result<void> validate_matching_config(const StoreConfig& requested,
                                                 const ActiveStoreEntry& active_entry,
                                                 const StoreStats& active) {
        if (requested.storage_mode != active_entry.storage_mode) {
            return Result<void>::error(
                StoreStatus::ErrorInvalidConfig,
                "Requested storage_mode=" + std::string(storage_mode_name(requested.storage_mode)) +
                " mismatches active store storage_mode=" + storage_mode_name(active_entry.storage_mode));
        }
        if (requested.lock_memory != active_entry.lock_memory) {
            return Result<void>::error(
                StoreStatus::ErrorInvalidConfig,
                "Requested lock_memory mismatches active store configuration");
        }
        if (requested.dimension > 0 && active.dimension > 0 &&
            requested.dimension != active.dimension) {
            return Result<void>::error(
                StoreStatus::ErrorDimensionMismatch,
                "Requested dim=" + std::to_string(requested.dimension) +
                " mismatches active store dim=" + std::to_string(active.dimension));
        }
        if (requested.precision != active.precision) {
            return Result<void>::error(
                StoreStatus::ErrorPrecisionMismatch,
                "Requested precision=" + std::string(precision_name(requested.precision)) +
                " mismatches active store precision=" + precision_name(active.precision));
        }
        if (requested.metric != active.metric) {
            return Result<void>::error(
                StoreStatus::ErrorInvalidConfig,
                "Requested metric=" + std::string(metric_name(requested.metric)) +
                " mismatches active store metric=" + metric_name(active.metric));
        }
        if (!active.space_id.empty() && !requested.space_id.empty() &&
            requested.space_id != active.space_id) {
            return Result<void>::error(
                StoreStatus::ErrorSpaceMismatch,
                "Requested space_id='" + requested.space_id +
                "' mismatches active store space_id='" + active.space_id + "'");
        }
        return Result<void>::success();
    }

    Result<StoreLease> acquire(const std::string& store_id) {
        StoreConfig def_cfg;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            def_cfg = cfg_.default_store_config;
        }
        return acquire(store_id, def_cfg);
    }

    StoreConfig default_store_config() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return cfg_.default_store_config;
    }

    Result<StoreLease> acquire(const std::string& store_id,
                               const StoreConfig& config) {
        if (store_id.empty()) {
            return Result<StoreLease>::error(StoreStatus::ErrorInvalidConfig, "store_id must not be empty");
        }
        if (config.dimension < 0 || config.sqlite_cache_kb <= 0 || config.sqlite_busy_timeout_ms < 0) {
            return Result<StoreLease>::error(StoreStatus::ErrorInvalidConfig, "Invalid StoreConfig parameters");
        }

        const bool ephemeral = (config.storage_mode == StorageMode::EphemeralRam);
        std::string norm_path;
        if (ephemeral) {
            if (!config.db_path.empty()) {
                return Result<StoreLease>::error(
                    StoreStatus::ErrorInvalidConfig,
                    "StoreConfig::db_path must be empty when storage_mode is EphemeralRam");
            }
        } else {
            std::string path_err;
            if (!normalize_absolute_db_path(config.db_path, norm_path, path_err)) {
                return Result<StoreLease>::error(StoreStatus::ErrorInvalidConfig, std::move(path_err));
            }
        }

        std::lock_guard<std::mutex> lock(mutex_);
        if (is_shutdown_) {
            return Result<StoreLease>::error(StoreStatus::ErrorShutdown, "RagStoreManager has been shut down");
        }

        auto it = stores_.find(store_id);
        if (it != stores_.end()) {
            if (!ephemeral && it->second->normalized_db_path != norm_path) {
                return Result<StoreLease>::error(
                    StoreStatus::ErrorInvalidConfig,
                    "store_id '" + store_id + "' already bound to a different db_path");
            }
            const StoreStats active_stats = it->second->store->stats();
            if (auto vr = validate_matching_config(config, *it->second, active_stats); !vr) {
                return Result<StoreLease>::error(vr.status, vr.error_message);
            }
            touch_lru_locked(store_id);

            // BUG-1 FIX: Create StoreLease BEFORE eviction loop so active_leases >= 1,
            // preventing this store from being evicted out from under us (UAF).
            auto entry = it->second;
            auto lease = StoreLease(std::make_unique<StoreLease::Impl>(entry));

            while (sat_add(total_ram_locked(), 0) > cfg_.max_total_ram_bytes) {
                if (!evict_one_lru_locked()) break;
            }

            return Result<StoreLease>::success(std::move(lease));
        }

        if (!ephemeral) {
            if (auto pit = path_to_store_id_.find(norm_path); pit != path_to_store_id_.end()) {
                return Result<StoreLease>::error(
                    StoreStatus::ErrorBusy,
                    "Database path '" + norm_path + "' is already open under store_id '" + pit->second + "'");
            }
        }

        StoreConfig open_cfg = config;
        open_cfg.db_path = norm_path;

        const size_t needed = estimate_needed_ram_for_open(norm_path, open_cfg);
        if (needed > cfg_.max_total_ram_bytes) {
            return Result<StoreLease>::error(
                StoreStatus::ErrorMemoryBudgetExceeded,
                "Store requires ~" + std::to_string(needed) +
                " bytes, exceeding max_total_ram_bytes=" + std::to_string(cfg_.max_total_ram_bytes));
        }

        // BUG-4 FIX: use sat_add to avoid overflow
        while (sat_add(total_ram_locked(), needed) > cfg_.max_total_ram_bytes) {
            if (!evict_one_lru_locked()) {
                return Result<StoreLease>::error(
                    StoreStatus::ErrorMemoryBudgetExceeded,
                    "Cannot evict enough idle stores to fit within max_total_ram_bytes");
            }
        }

        auto store = std::make_unique<RagStore>();
        if (auto r = store->open(open_cfg); !r) {
            return Result<StoreLease>::error(r.status, r.error_message);
        }

        auto entry = std::make_shared<ActiveStoreEntry>();
        entry->store_id           = store_id;
        entry->storage_mode       = config.storage_mode;
        entry->lock_memory        = config.lock_memory;
        entry->normalized_db_path = norm_path;
        entry->store              = std::move(store);

        lru_list_.push_front(store_id);
        entry->lru_it    = lru_list_.begin();
        stores_[store_id] = entry;
        if (!ephemeral) {
            path_to_store_id_[norm_path] = store_id;
        }

        auto lease = StoreLease(std::make_unique<StoreLease::Impl>(entry));
        return Result<StoreLease>::success(std::move(lease));
    }

    Result<void> flush(const std::string& store_id) {
        std::unique_ptr<StoreLease::Impl> lease;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = stores_.find(store_id);
            if (it == stores_.end()) {
                return Result<void>::error(StoreStatus::ErrorNotFound, "Store not active: " + store_id);
            }
            lease = std::make_unique<StoreLease::Impl>(it->second);
        }
        return lease->entry->store->flush();
    }

    Result<void> flush_all() {
        std::vector<std::unique_ptr<StoreLease::Impl>> leases;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            leases.reserve(stores_.size());
            for (const auto& kv : stores_) {
                leases.push_back(std::make_unique<StoreLease::Impl>(kv.second));
            }
        }
        for (const auto& lease : leases) {
            if (auto r = lease->entry->store->flush(); !r) return r;
        }
        return Result<void>::success();
    }

    Result<void> close_store(const std::string& store_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = stores_.find(store_id);
        if (it == stores_.end()) {
            return Result<void>::error(StoreStatus::ErrorNotFound, "Store not active: " + store_id);
        }
        if (it->second->active_leases.load(std::memory_order_acquire) > 0) {
            return Result<void>::error(StoreStatus::ErrorBusy, "Store is currently leased: " + store_id);
        }
        if (!it->second->normalized_db_path.empty()) {
            path_to_store_id_.erase(it->second->normalized_db_path);
        }
        if (cfg_.flush_on_evict && it->second->storage_mode == StorageMode::Disk) {
            (void)it->second->store->flush();
        }
        it->second->store->close();
        lru_list_.erase(it->second->lru_it);
        stores_.erase(it);
        return Result<void>::success();
    }

    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        is_shutdown_ = true;
        const bool flush_on_evict = cfg_.flush_on_evict;
        auto copy = std::move(stores_);
        stores_.clear();
        path_to_store_id_.clear();
        lru_list_.clear();

        for (auto& kv : copy) {
            if (kv.second && kv.second->store) {
                if (flush_on_evict && kv.second->storage_mode == StorageMode::Disk) {
                    (void)kv.second->store->flush();
                }
                kv.second->store->close();
            }
        }
    }

    bool is_active(const std::string& store_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return stores_.find(store_id) != stores_.end();
    }

    size_t active_store_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return stores_.size();
    }

    size_t total_estimated_ram_bytes() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return total_ram_locked();
    }

    std::vector<std::string> active_store_ids() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::vector<std::string>(lru_list_.begin(), lru_list_.end());
    }

private:
    mutable std::mutex mutex_;
    ManagerConfig cfg_;
    bool is_shutdown_ = false;
    std::unordered_map<std::string, std::shared_ptr<ActiveStoreEntry>> stores_;
    std::unordered_map<std::string, std::string> path_to_store_id_;
    std::list<std::string> lru_list_;

    void touch_lru_locked(const std::string& store_id) {
        auto it = stores_.find(store_id);
        if (it == stores_.end()) return;
        lru_list_.splice(lru_list_.begin(), lru_list_, it->second->lru_it);
    }

    size_t total_ram_locked() const {
        size_t total = 0;
        for (const auto& kv : stores_) {
            total += kv.second->store->stats().estimated_ram_bytes;
        }
        return total;
    }

    bool evict_one_lru_locked() {
        for (auto it = lru_list_.end(); it != lru_list_.begin();) {
            --it;
            const std::string victim_id = *it;
            auto sit = stores_.find(victim_id);
            if (sit == stores_.end()) continue;
            if (sit->second->active_leases.load(std::memory_order_acquire) != 0) continue;
            if (sit->second->storage_mode == StorageMode::EphemeralRam &&
                !cfg_.allow_ephemeral_evict) {
                continue;
            }
            if (!sit->second->normalized_db_path.empty()) {
                path_to_store_id_.erase(sit->second->normalized_db_path);
            }
            if (cfg_.flush_on_evict && sit->second->storage_mode == StorageMode::Disk) {
                (void)sit->second->store->flush();
            }
            sit->second->store->close();
            lru_list_.erase(it);
            stores_.erase(sit);
            return true;
        }
        return false;
    }
};

RagStoreManager::RagStoreManager() : impl_(std::make_unique<Impl>()) {}
RagStoreManager::~RagStoreManager() = default;

Result<void> RagStoreManager::configure(const ManagerConfig& config) {
    return impl_->configure(config);
}

Result<void> RagStoreManager::configure(const std::string& manager_config_path) {
    try {
        return impl_->configure(load_manager_config(manager_config_path));
    } catch (const std::exception& e) {
        return Result<void>::error(StoreStatus::ErrorInvalidConfig, e.what());
    }
}

Result<StoreLease> RagStoreManager::acquire(const std::string& store_id) {
    return impl_->acquire(store_id);
}

Result<StoreLease> RagStoreManager::acquire(const std::string& store_id,
                                            const StoreConfig& config) {
    return impl_->acquire(store_id, config);
}

Result<StoreLease> RagStoreManager::acquire(const std::string& store_id,
                                            const std::string& store_config_path) {
    try {
        StoreConfig cfg = load_store_config(store_config_path, impl_->default_store_config());
        return impl_->acquire(store_id, cfg);
    } catch (const std::exception& e) {
        return Result<StoreLease>::error(StoreStatus::ErrorInvalidConfig, e.what());
    }
}

StoreConfig RagStoreManager::default_store_config() const {
    return impl_->default_store_config();
}

Result<void> RagStoreManager::flush(const std::string& store_id) { return impl_->flush(store_id); }
Result<void> RagStoreManager::flush_all() { return impl_->flush_all(); }
Result<void> RagStoreManager::close_store(const std::string& store_id) { return impl_->close_store(store_id); }
void RagStoreManager::shutdown() { impl_->shutdown(); }
bool RagStoreManager::is_active(const std::string& store_id) const { return impl_->is_active(store_id); }
size_t RagStoreManager::active_store_count() const { return impl_->active_store_count(); }
size_t RagStoreManager::total_estimated_ram_bytes() const { return impl_->total_estimated_ram_bytes(); }
std::vector<std::string> RagStoreManager::active_store_ids() const { return impl_->active_store_ids(); }

} // namespace simulacrum::rag
