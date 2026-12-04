#pragma once

#include "agent/pipeline/context_assembler.hpp"
#include "agent/pipeline/focus_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::agent {

// Antrean persisten arus percakapan berkelanjutan (Lifelong Continuous Stream)
// di <storage_dir>/turn_stream.sqlite — aman terhadap crash & menyimpan FocusState.
class TurnStreamStore {
public:
    TurnStreamStore() = default;
    ~TurnStreamStore();

    TurnStreamStore(const TurnStreamStore&) = delete;
    TurnStreamStore& operator=(const TurnStreamStore&) = delete;

    bool open(const std::string& db_path, std::string& error_out, const std::string& session_id = "lam-chat");
    void close();
    bool is_open() const noexcept { return db_ != nullptr; }

    // Catat giliran bersih ke antrean "belum terkonsolidasi", kembalikan turn_id (> 0 jika sukses)
    int64_t append_turn(const std::string& role,
                        const std::string& content,
                        bool priority_marked,
                        int64_t created_at_ms);

    std::vector<WorkingTurn> get_unconsolidated_turns(size_t limit) const;
    size_t                   unconsolidated_count() const;
    bool                     mark_consolidated(int64_t up_to_turn_id);

    // Pulihkan N pesan terakhir untuk Working Memory saat startup ulang
    std::vector<WorkingTurn> get_recent_turns(size_t limit) const;

    // Persistensi FocusState lintas restart
    bool       save_focus_state(const FocusState& state);
    FocusState load_focus_state() const;

    bool clear_all();

private:
    std::string session_id_;
    mutable std::mutex mutex_;
    sqlite3*           db_ = nullptr;
};

} // namespace simulacrum::agent
