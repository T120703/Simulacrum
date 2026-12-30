#pragma once
#include "contextus/contextus.hpp"
#include "memoria/memoria.hpp"
#include "machina/request.hpp"
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::agent {

struct MemoryPipelineConfig {
    bool enabled = false;
    size_t segment_turns = 6;
    size_t max_active_episodes = 32;
    bool recall_history = true;
    bool recall_episodes = true;
    bool natural_statements = true;
};

struct HistoryTierConfig {
    bool enabled = true;
    size_t max_hits = 4;
    float min_score = 0.34f;
    bool include_related = true;
    size_t max_related_per_hit = 2;
    uint32_t max_hops = 1;
    std::string label_prefix = "[Riwayat sesi ini] ";
};

struct EpisodeTierConfig {
    bool enabled = true;
    size_t max_hits = 4;
    float min_score = 0.34f;
    size_t token_budget = 1024;
    std::string label_prefix = "[Episode] ";
};

struct AtomicTierConfig {
    bool enabled = true;
    std::vector<std::string> sectors = {"fact", "preference", "decision", "state", "procedure"};
    std::vector<std::string> template_ids = {
        "atomic.fact", "atomic.preference", "atomic.decision", "atomic.state", "atomic.procedure"
    };
    std::vector<std::string> domains = {"explicit-user-note", "consolidated-memory"};
    size_t max_hits = 6;
    size_t token_budget = 1024;
    bool allow_graph_expansion = true;
    uint32_t max_graph_hops = 1;
    std::string label_prefix = "[Memori] ";
};

struct MemoryRetrievalConfig {
    bool early_stop = true;
    size_t max_total_hits = 6;
    size_t token_budget = 1024;
    HistoryTierConfig history;
    EpisodeTierConfig episode;
    AtomicTierConfig atomic;
    memoria::Json recall_config;
    static MemoryRetrievalConfig from_json(const memoria::Json& j);
};

struct HistoryRetentionConfig {
    double ttl_hours = 24.0;          // Default: 1 day (24 hours); <= 0 disables TTL expiration
    bool prune_on_startup = true;
    bool prune_on_query = true;
    bool purge_links = true;
    int64_t ttl_ms() const {
        return ttl_hours > 0.0 ? static_cast<int64_t>(ttl_hours * 3600.0 * 1000.0) : 0;
    }
};

struct EpisodeRetentionConfig {
    double ttl_hours = 168.0;         // Default: 7 days (168 hours); <= 0 disables TTL expiration
    size_t max_active_episodes = 32;
    bool has_max_active_episodes = false;
    bool archive_expired = true;
    bool prune_on_startup = true;
    bool prune_on_query = true;
    int64_t ttl_ms() const {
        return ttl_hours > 0.0 ? static_cast<int64_t>(ttl_hours * 3600.0 * 1000.0) : 0;
    }
};

struct MemoryRetentionConfig {
    HistoryRetentionConfig history;
    EpisodeRetentionConfig episode;
    static MemoryRetentionConfig from_json(const memoria::Json& j);
};

struct ConsiliumLinkRef {
    std::string relation;        // "follows", "assists", "answers", "used_history", "shared_evidence", "related_to"
    std::string target_event_id;
};

struct ConsiliumHistoryEntry {
    int64_t id = 0;
    std::string session_id;
    uint64_t seq_no = 0;
    std::string event_id;
    int64_t timestamp_ms = 0;
    int64_t voluntas_id = 0;
    std::string kind;                             // "reply", "goal", "action", "maintenance", "custom"
    std::string status = "completed";             // "completed", "cancelled", "blocked"
    std::string visibility = "public";            // "public" or "private"
    std::string route;                            // e.g. "direct", "natural-statement", "assist", "thinking", "spontaneous:explore"
    std::string summary;                          // Voluntas AgendaItem summary
    std::string expression;                       // Behavior primary expression (when applicable)
    std::vector<std::string> intents;             // Intentio active_names
    memoria::Json context = memoria::Json::object(); // Structured execution context (input, outcome, grounding, persona, drives, contextus, steps)
    std::string search_text;                      // Searchable text derived from context for BM25 indexing
    std::string consolidation_status = "active";  // "active", "pending_compress", "compressed"
    std::vector<ConsiliumLinkRef> links;          // Explicit outgoing links attached to this execution
};

struct ConsiliumHistoryLink {
    std::string relation;        // forward or inverse label ("follows"/"precedes", "assists"/"assisted_by", "answers"/"answered_by", ...)
    std::string direction;       // "outgoing" or "incoming"
    uint32_t hop = 1;
    ConsiliumHistoryEntry entry;
};

struct ConsiliumHistoryMatch {
    float score = 0.0f;
    ConsiliumHistoryEntry entry;
    std::vector<ConsiliumHistoryLink> related;
};

struct HistoryQuery {
    std::string query;           // Optional free-text BM25 query
    std::string event_id;        // Optional exact Consilium event_id lookup
    int64_t voluntas_id = 0;     // Optional Voluntas IntentionId filter (>0)
    std::string kind;            // Optional kind filter ("reply", "goal", ...)
    std::string route;           // Optional route filter ("natural-statement", "assist", ...)
    std::string intent;          // Optional Intentio active intent filter
    int64_t min_timestamp_ms = 0; // Optional TTL cutoff: exclude entries with timestamp_ms <= min_timestamp_ms
    bool include_private = false;
    bool include_related = true;
    uint32_t max_hops = 1;
    size_t max_related_per_hit = 4;
    size_t max_hits = 4;
    float min_score = 0.34f;
};

struct HistorySegment {
    std::string session_id;
    uint64_t from_seq = 0;
    uint64_t to_seq = 0;
    std::vector<ConsiliumHistoryEntry> entries;
};

struct EpisodeEntry {
    std::string episode_id;
    std::string session_id;
    uint64_t from_turn = 0;
    uint64_t to_turn = 0;
    int64_t created_at_ms = 0;
    std::string state; // "unassociated", "associated", "archived"
    std::string title;
    std::string summary;
    std::vector<std::string> events;
};

struct LedgerStats {
    size_t active_history = 0;
    size_t pending_history = 0;
};

// Persistent ledger for Tier 1 session history stored as a structured list of
// executed Consilium items along with their execution context and causal links.
// Tier 2 (Episode) and Tier 3 (Atomic) live entirely inside MemoriaStore.
class MemoryLedger {
public:
    explicit MemoryLedger(const std::string& db_path);
    ~MemoryLedger();
    MemoryLedger(const MemoryLedger&) = delete;
    MemoryLedger& operator=(const MemoryLedger&) = delete;

    // Tier 1: Executed Consilium history with context & relationships
    void append_consilium(const ConsiliumHistoryEntry& entry);
    void link_consilium(const std::string& session_id,
                        const std::string& source_event_id,
                        const std::string& target_event_id,
                        const std::string& relation);
    size_t prune_expired(int64_t now_ms, int64_t ttl_ms, bool purge_links = true);
    bool mark_segment_pending(const std::string& session_id, size_t segment_turns);
    bool close_session(const std::string& session_id);
    bool recover_stale_sessions(const std::string& current_session);
    std::optional<HistorySegment> next_pending_segment() const;
    void mark_history_compressed(const std::vector<int64_t>& row_ids);
    std::vector<ConsiliumHistoryEntry> list_session_history(const std::string& session_id,
                                                            bool include_private = true) const;
    std::vector<ConsiliumHistoryLink> related_entries(const std::string& session_id,
                                                      const std::string& event_id,
                                                      bool include_private = false,
                                                      uint32_t max_hops = 1,
                                                      size_t max_related = 8) const;
    std::vector<ConsiliumHistoryMatch> query_history(const std::string& session_id,
                                                     const HistoryQuery& query) const;
    std::vector<contextus::Entry> search_history(const std::string& session_id,
                                                 const std::string& query,
                                                 size_t max_hits = 4,
                                                 float min_score = 0.34f,
                                                 const std::string& label_prefix = "[Riwayat sesi ini] ",
                                                 bool include_private = false,
                                                 bool include_related = true,
                                                 size_t max_related_per_hit = 2,
                                                 uint32_t max_hops = 1,
                                                 int64_t min_timestamp_ms = 0) const;
    LedgerStats stats() const;

private:
    mutable std::mutex mutex_;
    sqlite3* db_ = nullptr;
};

namespace consolidation {

struct CompressedEpisode {
    bool keep = false;
    std::string title;
    std::string summary;
    std::vector<std::string> events;
};

struct AtomicLinkSpec {
    std::string target_id;
    memoria::RelationType relation = memoria::RelationType::RelatedTo;
};

struct AtomicItemSpec {
    std::string template_id; // atomic.fact, atomic.preference, atomic.decision, atomic.state, atomic.procedure
    std::string text;
    std::string epistemic = "user_fact"; // user_fact or hypothesis
    std::string action = "add";          // add or supersede
    std::string target_id;
    bool interlocutor = false;
    std::vector<AtomicLinkSpec> links;
};

// Configure tool schemas & prompts for ThinkingLoop Stage 1 (History -> Episode)
// and Stage 2 (Episode -> Atomic + Graph Association).
void configure_compress(machina::ChatInput& chat, const HistorySegment& segment);
CompressedEpisode parse_compress_result(const std::string& raw);

void configure_associate(machina::ChatInput& chat, const EpisodeEntry& episode,
                         const std::vector<memoria::MemoryRecord>& candidates,
                         bool allow_recall);
struct AssociateCall {
    std::string name; // "recall" or "commit_atomic"
    std::string recall_query;
    std::vector<AtomicItemSpec> items;
};
AssociateCall parse_associate_call(const std::string& raw);

} // namespace consolidation
} // namespace simulacrum::agent
