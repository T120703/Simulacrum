#pragma once
#include "memoria/engine/memoria_config.hpp"
#include "memoria/engine/memoria_types.hpp"
#include "memoria/common/status.hpp"
#include "memoria/hcsr_graph/hcsr_graph_index.hpp"
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
struct sqlite3;
namespace simulacrum::memoria {
struct IndexRetryEntry {
 std::string memory_id, sector_id;
 uint64_t record_version=0;
 std::vector<float> embedding;
};
class CoordinatorDB {
public:
 CoordinatorDB()=default; ~CoordinatorDB(); CoordinatorDB(const CoordinatorDB&)=delete; CoordinatorDB& operator=(const CoordinatorDB&)=delete;
 Result<void> open(const std::string&,const MemoriaConfig&); void close(); bool is_open() const noexcept;
 Result<void> begin_transaction(); Result<void> commit_transaction(); void rollback_transaction() noexcept;
 uint64_t store_revision() const noexcept; Result<uint64_t> bump_store_revision();
 Result<void> allocate_ids(const std::string&,std::string&,uint32_t&);
 Result<void> upsert_location(const MemoryLocation&);
 Result<void> update_status(const std::string&,const std::string&,int32_t,uint64_t,int64_t);
 Result<void> set_has_conflict(const std::string&,bool,uint64_t,int64_t);
 Result<bool> remove_location(const std::string&);
 Result<MemoryLocation> find_location(const std::string&) const; Result<MemoryLocation> find_location_by_node_id(uint32_t) const;
 std::optional<uint64_t> get_record_version(const std::string&) const;
 Result<std::vector<MemoryLocation>> list_locations(const std::string& sector_id="",const std::string& status_filter="") const;
 Result<std::vector<MemoryLocation>> list_pinned_active_locations() const; Result<void> fill_stats(MemoriaStats&) const;
 Result<void> enqueue_index_retry(const IndexRetryEntry&);
 Result<std::vector<IndexRetryEntry>> list_index_retries(const std::string& sector_id="") const;
 Result<void> remove_index_retry(const std::string& memory_id);
 Result<void> enqueue_episode_consolidation(const EpisodeQueueEntry&);
 Result<void> mark_episode_consolidation_state(const std::string& episode_id,const std::string& state);
 std::optional<EpisodeQueueEntry> next_unassociated_episode() const;
 std::string latest_episode_queue_id() const;
 std::vector<std::string> episode_queue_ids_exceeding(size_t max_active) const;
 std::vector<std::string> episode_ids_expired(int64_t now_ms,int64_t ttl_ms) const;
 size_t active_episode_queue_count() const;
 SqliteHandleView handle_view() const noexcept;
private:
 Result<void> exec_locked(const char*); Result<void> init_schema_locked(); Result<uint64_t> read_meta_u64_locked(const char*) const; Result<uint64_t> next_sequence_locked(const char*);
 mutable std::mutex mutex_; sqlite3* db_=nullptr; std::atomic<uint64_t> revision_{0};
};
}
