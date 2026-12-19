#pragma once

#include "memoria/vector_index/vector_store.hpp"
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::memoria {
class StoreLease {
public:
    StoreLease() = default;
    ~StoreLease();
    StoreLease(const StoreLease&) = delete;
    StoreLease& operator=(const StoreLease&) = delete;
    StoreLease(StoreLease&&) noexcept;
    StoreLease& operator=(StoreLease&&) noexcept;
    VectorStore* get() const noexcept;
    VectorStore* operator->() const noexcept { return get(); }
    VectorStore& operator*() const noexcept { return *get(); }
    explicit operator bool() const noexcept { return get() != nullptr; }
private:
    friend class VectorStoreManager;
    class Impl;
    explicit StoreLease(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

struct StoreAcquireRequest {
    std::string store_id;
    VectorStoreConfig config;
};

class VectorStoreManager {
public:
    VectorStoreManager();
    ~VectorStoreManager();
    VectorStoreManager(const VectorStoreManager&) = delete;
    VectorStoreManager& operator=(const VectorStoreManager&) = delete;
    Result<void> configure(const VectorManagerConfig& config);
    Result<StoreLease> acquire(const std::string& store_id);
    Result<StoreLease> acquire(const std::string& store_id, const VectorStoreConfig& config);
    Result<std::vector<StoreLease>> acquire_batch(const std::vector<StoreAcquireRequest>& requests);
    VectorStoreConfig default_store_config() const;
    Result<void> pin_store(const std::string& store_id);
    Result<void> unpin_store(const std::string& store_id);
    bool is_pinned(const std::string& store_id) const;
    Result<void> flush(const std::string& store_id);
    Result<void> flush_all();
    Result<void> close_store(const std::string& store_id);
    void shutdown();
    bool is_active(const std::string& store_id) const;
    size_t active_store_count() const;
    size_t total_estimated_ram_bytes() const;
    std::vector<std::string> active_store_ids() const;
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace simulacrum::memoria
