#pragma once

#include "rag-store/rag_store.hpp"
#include "rag-store/store_config.hpp"
#include "rag-store/store_status.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::rag {

class StoreLease {
public:
    StoreLease() = default;
    ~StoreLease();

    StoreLease(const StoreLease&) = delete;
    StoreLease& operator=(const StoreLease&) = delete;
    StoreLease(StoreLease&&) noexcept;
    StoreLease& operator=(StoreLease&&) noexcept;

    RagStore* get() const;
    RagStore* operator->() const { return get(); }
    RagStore& operator*() const { return *get(); }
    explicit operator bool() const { return get() != nullptr; }

private:
    friend class RagStoreManager;
    class Impl;
    explicit StoreLease(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

class RagStoreManager {
public:
    RagStoreManager();
    ~RagStoreManager();

    RagStoreManager(const RagStoreManager&) = delete;
    RagStoreManager& operator=(const RagStoreManager&) = delete;

    Result<void> configure(const ManagerConfig& config);
    Result<void> configure(const std::string& manager_config_path);

    Result<StoreLease> acquire(const std::string& store_id);
    Result<StoreLease> acquire(const std::string& store_id,
                               const StoreConfig& config);
    Result<StoreLease> acquire(const std::string& store_id,
                               const std::string& store_config_path);

    StoreConfig default_store_config() const;

    Result<void> flush(const std::string& store_id);
    Result<void> flush_all();
    Result<void> close_store(const std::string& store_id);
    void         shutdown();

    bool                     is_active(const std::string& store_id) const;
    size_t                   active_store_count() const;
    size_t                   total_estimated_ram_bytes() const;
    std::vector<std::string> active_store_ids() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::rag
