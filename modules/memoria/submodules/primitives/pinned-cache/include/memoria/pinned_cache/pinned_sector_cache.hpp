#pragma once

#include "memoria/schema_registry/schema_registry.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace simulacrum::memoria {

enum class PinnedOverflowPolicy : uint8_t { Reject = 0, DegradeToDisk = 1 };
struct PinnedCacheConfig {
    size_t global_ram_budget_bytes = 4ull * 1024 * 1024;
    PinnedOverflowPolicy overflow_policy = PinnedOverflowPolicy::Reject;
};
struct PinnedEntry {
    MemoryRecord record;
    ProjectedGovernance gov;
    std::string prompt_slot;
    int32_t slot_order = 50;
    std::string slot_header;
    std::string rendered_compact;
    std::string rendered_full;
    size_t compact_tokens = 0;
    size_t full_tokens = 0;
    size_t estimated_ram_bytes = 0;
};
struct SectorFilter {
    std::string topic_id;
    std::vector<std::string> required_tags;
    std::optional<ActivationMode> activation;
    std::optional<PolicyEffect> effect;
};
struct TriggerFilter {
    std::string topic_id;
    std::vector<std::string> sectors;
    std::vector<std::string> context_tags;
};
struct TriggerMatchResult {
    bool blocked = false;
    std::vector<PinnedEntry> blocking_entries;
    std::vector<PinnedEntry> required_entries;
    std::vector<PinnedEntry> inform_entries;
    std::vector<PinnedEntry> all_matches;
};
struct PinnedContextRequest {
    std::string topic_id;
    std::vector<std::string> context_tags;
    std::vector<std::string> trigger_keys;
    std::vector<std::string> include_slots;
    RenderMode preferred_mode = RenderMode::Compact;
    size_t max_tokens = 512;
};
struct PinnedSlotSection {
    std::string prompt_slot;
    int32_t slot_order = 50;
    std::string slot_header;
    std::vector<std::string> memory_ids;
    std::vector<std::string> lines;
    size_t tokens_used = 0;
};
struct PinnedContextBundle {
    std::vector<PinnedSlotSection> sections;
    std::string assembled_text;
    size_t total_tokens = 0;
    size_t omitted_count = 0;
};
struct PinnedCacheStats {
    size_t entry_count = 0;
    size_t total_ram_bytes = 0;
    size_t global_ram_budget_bytes = 0;
    std::vector<std::string> active_sectors;
    std::unordered_map<std::string, size_t> ram_by_sector;
    std::unordered_map<std::string, size_t> count_by_sector;
};

class PinnedSectorCache {
public:
    explicit PinnedSectorCache(PinnedCacheConfig cfg = {});
    void configure(PinnedCacheConfig cfg);
    void set_sector_budget(const std::string& sector, size_t bytes);
    void clear();
    Result<bool> upsert(const MemoryRecord& record, const SchemaRegistry& schema);
    bool remove(const std::string& memory_id);
    void remove_sector(const std::string& sector);
    std::optional<PinnedEntry> get(const std::string& memory_id) const;
    bool contains(const std::string& memory_id) const;
    std::vector<PinnedEntry> list_sector(const std::string& sector,
                                         const SectorFilter& filter = {}) const;
    std::optional<PinnedEntry> get_by_key(const std::string& lookup_key,
                                          const std::string& sector_id = "",
                                          const std::string& topic_id = "") const;
    TriggerMatchResult match_triggers(const std::vector<std::string>& trigger_keys,
                                     const TriggerFilter& filter = {}) const;
    PinnedContextBundle assemble_pinned_context(const PinnedContextRequest& request = {}) const;
    PinnedCacheStats stats() const;
    static size_t estimate_tokens(const std::string& text) noexcept;

private:
    using IdSet = std::unordered_set<std::string>;
    void erase_locked(const std::string& memory_id);
    size_t sector_budget_locked(const std::string& sector) const;
    static bool topic_matches(const PinnedEntry& entry, const std::string& topic);
    static bool tags_match(const PinnedEntry& entry, const std::vector<std::string>& tags);

    PinnedCacheConfig config_;
    mutable std::shared_mutex mutex_;
    std::unordered_map<std::string, PinnedEntry> by_id_;
    std::unordered_map<std::string, IdSet> by_sector_;
    std::unordered_map<std::string, IdSet> by_slot_always_;
    std::unordered_map<std::string, IdSet> by_lookup_key_;
    std::unordered_map<std::string, IdSet> by_trigger_key_;
    std::unordered_map<std::string, size_t> sector_budgets_;
    std::unordered_map<std::string, size_t> schema_sector_budgets_;
};

} // namespace simulacrum::memoria
