#pragma once

#include "consilium/voluntas/voluntas_types.hpp"

#include <memory>
#include <shared_mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::consilium::voluntas {

struct SqliteHandleView {
    sqlite3* db = nullptr;
    std::shared_mutex* mutex = nullptr;
};

class IAgendaStore {
public:
    virtual ~IAgendaStore() = default;
    // Compatibility for existing callers. Only the canonical operations are virtual.
    IntentionId create_item(AgendaItem item){return create(std::move(item));}
    bool update_item(const AgendaItem& item){return update(item);}
    std::optional<AgendaItem> get_item(IntentionId id) const{return get(id);}
    std::vector<AgendaItem> list_items(const AgendaFilter& filter={}) const{return list(filter);}
    PruneResult prune(const PruneOptions& options={}){return prune_closed(options);}
    virtual bool is_open() const = 0;
    virtual std::string last_error() const { return {}; }
    virtual IntentionId create(AgendaItem item) = 0;
    virtual bool update(const AgendaItem& item) = 0;
    virtual bool create_batch(const std::vector<AgendaBatchEntry>& entries,
                              std::vector<IntentionId>* ids = nullptr) = 0;
    virtual std::optional<AgendaItem> get(IntentionId id) const = 0;
    virtual std::vector<AgendaItem> list(const AgendaFilter& filter = {}) const = 0;
    virtual int64_t add_revision(WorkRevision revision) = 0;
    virtual std::vector<WorkRevision> list_revisions(IntentionId item_id = 0) const = 0;
    virtual PruneResult prune_closed(const PruneOptions& options = {}) = 0;
    virtual void clear() = 0;
};

class InMemoryAgendaStore final : public IAgendaStore {
public:
    bool is_open() const override { return true; }
    IntentionId create(AgendaItem item) override;
    bool update(const AgendaItem& item) override;
    bool create_batch(const std::vector<AgendaBatchEntry>& entries,
                      std::vector<IntentionId>* ids = nullptr) override;
    std::optional<AgendaItem> get(IntentionId id) const override;
    std::vector<AgendaItem> list(const AgendaFilter& filter = {}) const override;
    int64_t add_revision(WorkRevision revision) override;
    std::vector<WorkRevision> list_revisions(IntentionId item_id = 0) const override;
    PruneResult prune_closed(const PruneOptions& options = {}) override;
    void clear() override;
private:
    mutable std::shared_mutex mutex_;
    IntentionId next_id_ = 1;
    int64_t next_revision_id_ = 1;
    std::vector<AgendaItem> items_;
    std::vector<WorkRevision> revisions_;
};

class SqliteAgendaStore final : public IAgendaStore {
public:
    SqliteAgendaStore() = default;
    ~SqliteAgendaStore() override;
    SqliteAgendaStore(const SqliteAgendaStore&) = delete;
    SqliteAgendaStore& operator=(const SqliteAgendaStore&) = delete;
    bool open(const std::string& path, std::string* error_out = nullptr);
    bool attach(SqliteHandleView handle, std::string* error_out = nullptr);
    void close();
    bool is_open() const override;
    std::string last_error() const override { std::shared_lock lock(state_mutex_);return last_error_; }
    IntentionId create(AgendaItem item) override;
    bool update(const AgendaItem& item) override;
    bool create_batch(const std::vector<AgendaBatchEntry>& entries,
                      std::vector<IntentionId>* ids = nullptr) override;
    std::optional<AgendaItem> get(IntentionId id) const override;
    std::vector<AgendaItem> list(const AgendaFilter& filter = {}) const override;
    int64_t add_revision(WorkRevision revision) override;
    std::vector<WorkRevision> list_revisions(IntentionId item_id = 0) const override;
    PruneResult prune_closed(const PruneOptions& options = {}) override;
    void clear() override;
private:
    void close_locked();
    mutable std::shared_mutex state_mutex_;
    mutable std::shared_mutex owned_db_mutex_;
    sqlite3* db_ = nullptr;
    std::shared_mutex* db_mutex_ = nullptr;
    bool owns_db_ = false;
    mutable std::string last_error_;
};

} // namespace simulacrum::consilium::voluntas
