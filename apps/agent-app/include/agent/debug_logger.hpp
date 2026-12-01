#pragma once

#include <cstddef>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace simulacrum::agent {

enum class LogTag {
    System,
    UserInput,
    Intent,
    Focus,
    Persona,
    Emotion,
    MemoryL1,
    MemoryL2,
    Context,
    LlmChat,
    Consolidate,
    Error
};

const char* log_tag_name(LogTag tag);

struct DebugLoggerConfig {
    bool        enabled               = false;
    std::string log_file              = "logs/agent_debug.log";
    bool        log_full_prompt       = true;
    bool        log_llm_reasoning     = true;
    bool        log_consolidation_raw = true;
    size_t      ring_buffer_size      = 100;
};

// Thread-safe trace logger untuk melacak seluruh alur kerja agent (sistem, input user,
// intent, fokus, recall L1/L2, Posisi 3, generasi LLM, & konsolidasi) tanpa mengganggu TUI ncurses.
class AgentDebugLogger {
public:
    AgentDebugLogger() = default;
    ~AgentDebugLogger();

    AgentDebugLogger(const AgentDebugLogger&) = delete;
    AgentDebugLogger& operator=(const AgentDebugLogger&) = delete;

    bool configure(const DebugLoggerConfig& cfg);
    void close();

    void set_enabled(bool v);
    bool enabled() const;
    const DebugLoggerConfig& config() const { return cfg_; }

    // Tulis 1 baris ringkasan + opsional blok detail multi-baris (auto-flush ke file)
    void log(LogTag tag, const std::string& summary, const std::string& detail_block = "");

    // Ambil N entri terakhir dari ring buffer RAM (untuk perintah /trace di TUI)
    std::vector<std::string> recent_entries(size_t max_count = 20) const;
    void clear_ring_buffer();

private:
    static std::string format_timestamp_now();
    bool open_file_locked();

    mutable std::mutex      mutex_;
    DebugLoggerConfig       cfg_;
    std::ofstream           file_;
    std::deque<std::string> ring_;
};

} // namespace simulacrum::agent
