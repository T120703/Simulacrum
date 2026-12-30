#pragma once

#include "memoria/embedding/embedding_adapter.hpp"
#include "memoria/embedding/reranker_adapter.hpp"
#include "memoria/engine/memoria_config.hpp"
#include "memoria/engine/memoria_types.hpp"
#include "memoria/pinned_cache/pinned_sector_cache.hpp"
#include "memoria/recall/recall_types.hpp"
#include "memoria/schema_registry/schema_registry.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::memoria {

class MemoriaStore {
public:
    MemoriaStore();
    ~MemoriaStore();
    MemoriaStore(const MemoriaStore&) = delete;
    MemoriaStore& operator=(const MemoriaStore&) = delete;

    Result<void> open(const MemoriaConfig& config, EmbeddingAdapter::Ptr embedder = nullptr);
    Result<void> open(const std::string& config_json_path, EmbeddingAdapter::Ptr embedder = nullptr);
    Result<void> flush();
    void close();
    bool is_open() const;
    bool is_read_only() const;
    bool is_lexical_only() const;
    size_t sector_search_budget(const std::string& sector) const;

    Result<MemoryRecord> add(const std::string& template_id, const Json& input_payload,
                             MutationOrigin origin = MutationOrigin::User);
    Result<MemoryRecord> add(const std::string& template_id, const Json& input_payload,
                             const std::vector<float>& embedding,
                             MutationOrigin origin = MutationOrigin::User);
    Result<MemoryRecord> overwrite(const std::string& memory_id, const Json& updated_payload,
                                   const std::string& new_template_id = "",
                                   MutationOrigin origin = MutationOrigin::User);
    Result<MemoryRecord> overwrite(const std::string& memory_id, const Json& updated_payload,
                                   const std::vector<float>& embedding,
                                   const std::string& new_template_id = "",
                                   MutationOrigin origin = MutationOrigin::User);
    Result<SupersedeResult> supersede(const std::string& old_memory_id, const Json& replacement_payload,
                                      const std::string& new_template_id = "",
                                      MutationOrigin origin = MutationOrigin::User);
    Result<SupersedeResult> supersede(const std::string& old_memory_id, const Json& replacement_payload,
                                      const std::vector<float>& embedding,
                                      const std::string& new_template_id = "",
                                      MutationOrigin origin = MutationOrigin::User);
    Result<DeleteResult> archive(const std::string& memory_id, MutationOrigin origin = MutationOrigin::User);
    Result<DeleteResult> remove(const std::string& memory_id, MutationOrigin origin = MutationOrigin::User);
    Result<MemoryRecord> get(const std::string& memory_id) const;
    Result<MemoryLocation> locate(const std::string& memory_id) const;

    Result<std::vector<MemoryRecord>> list_sector(const std::string& sector_id,
                                                  const SectorFilter& filter = {}) const;
    Result<MemoryRecord> get_by_key(const std::string& lookup_key,
                                    const std::string& sector_id = "",
                                    const std::string& topic_id = "") const;
    Result<TriggerMatchResult> match_triggers(const std::vector<std::string>& trigger_keys,
                                              const TriggerFilter& filter = {}) const;
    Result<PinnedContextBundle> assemble_pinned_context(const PinnedContextRequest& req = {}) const;
    Result<void> pin_sector(const std::string& sector_id);
    Result<void> unpin_sector(const std::string& sector_id);

    // The first text is the query, followed by document examples.
    std::vector<std::vector<float>> classification_embeddings(
        const std::string& query,const std::vector<std::string>& examples) const;
    Result<SearchResult> search(const std::string& query_text, const SearchQuery& query = {}) const;
    Result<SearchResult> search(const std::vector<float>& query_vector, const SearchQuery& query = {}) const;
    Result<SearchResult> search_by_anchor(const SearchQuery& query) const;

    Result<RecallResult> recall(const RecallRequest& request) const;
    Result<RecallResult> recall_for_scope(const std::string& scope_key, const RecallRequest& request);
    std::optional<RecallFrame> get_recall_frame(const std::string& scope_key) const;
    void release_recall_scope(const std::string& scope_key);
    void invalidate_recall_scopes();

    Result<MemoryLink> link(const std::string& source_id, const std::string& target_id,
                            RelationType relation, const std::string& origin_episode_id = "",
                            MutationOrigin origin = MutationOrigin::User);
    Result<bool> unlink(const std::string& source_id, const std::string& target_id,
                        RelationType relation, MutationOrigin origin = MutationOrigin::User);
    Result<GraphTraverseResult> traverse(const std::vector<std::string>& start_ids,
                                         const GraphQuery& query = {}) const;
    Result<GraphTraverseResult> get_supersede_chain(const std::string& memory_id, int max_depth = 5) const;
    Result<GraphTraverseResult> get_conflicts(const std::string& memory_id) const;

    uint64_t subscribe_events(EventCallback callback);
    void unsubscribe_events(uint64_t subscription_id);
    void set_reranker(RerankerAdapter::Ptr reranker);
    void set_recall_config(const RecallConfig& config);
    RecallConfig recall_config() const;
    const SchemaRegistry& schema() const;
    std::string render_record(const MemoryRecord& record, RenderMode mode = RenderMode::Compact) const;
    std::string render_records(const std::vector<MemoryRecord>& records,
                               RenderMode mode = RenderMode::Compact,
                               const std::string& separator = "\n") const;
    Result<void> enqueue_unconsolidated_episode(const EpisodeQueueEntry& entry);
    Result<void> mark_episode_consolidation_state(const std::string& episode_id,
                                                  const std::string& state);
    std::optional<EpisodeQueueEntry> next_unconsolidated_episode() const;
    std::string latest_consolidated_episode_id() const;
    std::vector<std::string> episodes_exceeding_retention(size_t max_active) const;
    Result<std::vector<std::string>> archive_expired_episodes(int64_t now_ms, int64_t ttl_ms);
    size_t active_episode_count() const;
    Result<RecallResult> search_episodes(const std::string& query_text,
                                         size_t max_hits = 4,
                                         float min_score = 0.34f,
                                         size_t token_budget = 1024) const;

    Result<void> rebuild_search_index();
    MemoriaStats stats() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::memoria
