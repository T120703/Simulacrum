#pragma once
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::agent {

struct NoteRecord {
    std::string note_id;
    std::string title;
    std::string content;
    std::vector<std::string> tags;
    std::vector<std::string> source_refs;
    int64_t created_at_ms = 0;
    int64_t updated_at_ms = 0;
};

struct NoteSummary {
    std::string note_id;
    std::string title;
    std::vector<std::string> tags;
    size_t total_chars = 0;
    int64_t updated_at_ms = 0;
};

struct NoteSearchHit {
    std::string note_id;
    std::string title;
    std::vector<std::string> tags;
    double score = 0.0;
    std::string snippet;
    bool truncated = false;
    size_t total_chars = 0;
    int64_t updated_at_ms = 0;
};

struct NoteReadResult {
    std::string note_id;
    std::string title;
    std::vector<std::string> tags;
    std::vector<std::string> source_refs;
    std::string content;
    size_t offset = 0;
    size_t next_offset = 0;
    size_t total_chars = 0;
    bool has_more = false;
    int64_t updated_at_ms = 0;
};

// Durable, reactive, detailed NoteStore backed by its own SQLite database (notes.sqlite).
// Strictly separated from proactive Memory (MemoriaStore / MemoryLedger).
class NoteStore {
public:
    explicit NoteStore(const std::string& db_path);
    ~NoteStore();
    NoteStore(const NoteStore&) = delete;
    NoteStore& operator=(const NoteStore&) = delete;

    NoteRecord create(const std::string& title,
                      const std::string& content,
                      const std::vector<std::string>& tags = {},
                      const std::vector<std::string>& source_refs = {},
                      int64_t now_ms = 0);

    std::optional<NoteRecord> update(const std::string& note_id,
                                     const std::string& content,
                                     const std::string& mode = "replace",
                                     const std::optional<std::string>& title = std::nullopt,
                                     const std::optional<std::vector<std::string>>& tags = std::nullopt,
                                     const std::optional<std::vector<std::string>>& source_refs = std::nullopt,
                                     int64_t now_ms = 0);

    std::optional<NoteRecord> get(const std::string& note_id) const;
    bool remove(const std::string& note_id);
    std::vector<NoteSummary> list(size_t limit = 20, const std::string& tag_filter = {}) const;
    std::vector<NoteSearchHit> search(const std::string& query,
                                      const std::string& tag_filter = {},
                                      size_t max_hits = 8,
                                      size_t snippet_chars = 240) const;
    std::optional<NoteReadResult> read_detail(const std::string& note_id,
                                              const std::string& focus = {},
                                              size_t offset = 0,
                                              size_t max_chars = 2400) const;
    size_t count() const;

private:
    void init_schema();
    std::string next_note_id_locked();

    sqlite3* db_ = nullptr;
    mutable std::mutex mutex_;
};

// Deterministic cue check for whether user input explicitly asks to list, read, search, update, or save notes.
bool needs_notes_access(const std::string& input);

} // namespace simulacrum::agent
