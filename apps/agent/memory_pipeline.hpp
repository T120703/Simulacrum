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

struct HistoryRow {
    int64_t id = 0;
    std::string session_id;
    uint64_t turn_no = 0;
    std::string event_id;
    int64_t timestamp_ms = 0;
    std::string user_text;
    std::string speaker_text;
};

struct HistorySegment {
    std::string session_id;
    uint64_t from_turn = 0;
    uint64_t to_turn = 0;
    std::vector<HistoryRow> rows;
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
    size_t unassociated_episodes = 0;
    size_t associated_episodes = 0;
    size_t archived_episodes = 0;
};

// Persistent ledger for the 3-tier natural memory pipeline:
//   Tier 1: History  (full uncompressed session transcript)
//   Tier 2: Episode  (filtered & compressed, cross-session, retention-bounded)
//   Tier 3: Atomic   (Memoria graph nodes associated across atomics)
class MemoryLedger {
public:
    explicit MemoryLedger(const std::string& db_path);
    ~MemoryLedger();
    MemoryLedger(const MemoryLedger&) = delete;
    MemoryLedger& operator=(const MemoryLedger&) = delete;

    // Tier 1: Uncompressed session history
    void append_history(const std::string& session_id, uint64_t turn_no,
                        const std::string& event_id, int64_t timestamp_ms,
                        const std::string& user_text, const std::string& speaker_text);
    bool mark_segment_pending(const std::string& session_id, size_t segment_turns);
    bool close_session(const std::string& session_id);
    bool recover_stale_sessions(const std::string& current_session);
    std::optional<HistorySegment> next_pending_segment() const;
    void mark_history_compressed(const std::vector<int64_t>& row_ids);
    std::vector<contextus::Entry> search_history(const std::string& session_id,
                                                 const std::string& query,
                                                 size_t max_hits = 4) const;

    // Tier 2: Compressed episodes
    void record_episode(const EpisodeEntry& ep);
    std::string latest_episode_id() const;
    std::optional<EpisodeEntry> next_unassociated_episode() const;
    void mark_episode_state(const std::string& episode_id, const std::string& state);
    std::vector<std::string> episodes_exceeding_limit(size_t max_active) const;
    std::vector<contextus::Entry> search_episodes(const std::string& query,
                                                  size_t max_hits = 4) const;
    size_t active_episode_count() const;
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
