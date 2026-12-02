#include "agent/app/debug_logger.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::agent {

const char* log_tag_name(LogTag tag) {
    switch (tag) {
        case LogTag::System:      return "SYSTEM";
        case LogTag::UserInput:   return "USER_INPUT";
        case LogTag::Intent:      return "INTENT";
        case LogTag::Focus:       return "FOCUS";
        case LogTag::Persona:     return "PERSONA";
        case LogTag::Emotion:     return "EMOTION";
        case LogTag::MemoryL1:    return "MEMORY_L1";
        case LogTag::MemoryL2:    return "MEMORY_L2";
        case LogTag::Context:     return "CONTEXT";
        case LogTag::LlmChat:     return "LLM_CHAT";
        case LogTag::Consolidate: return "CONSOLIDATE";
        case LogTag::Error:       return "ERROR";
    }
    return "SYSTEM";
}

AgentDebugLogger::~AgentDebugLogger() {
    close();
}

std::string AgentDebugLogger::format_timestamp_now() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms  = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t tt = system_clock::to_time_t(now);
    std::tm tm_local{};
#if defined(_WIN32)
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::put_time(&tm_local, "%Y-%m-%d %H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << ms.count();
    return oss.str();
}

bool AgentDebugLogger::open_file_locked() {
    if (file_.is_open()) file_.close();
    if (!cfg_.enabled || cfg_.log_file.empty()) return true;

    std::error_code ec;
    const std::filesystem::path p(cfg_.log_file);
    if (!p.parent_path().empty()) {
        std::filesystem::create_directories(p.parent_path(), ec);
        if (ec) return false;
    }
    file_.open(p, std::ios::out | std::ios::app | std::ios::binary);
    return file_.is_open();
}

bool AgentDebugLogger::configure(const DebugLoggerConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_ = cfg;
    if (cfg_.ring_buffer_size == 0) cfg_.ring_buffer_size = 50;
    return open_file_locked();
}

void AgentDebugLogger::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
}

void AgentDebugLogger::set_enabled(bool v) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.enabled = v;
    if (v && !file_.is_open() && !cfg_.log_file.empty()) {
        (void)open_file_locked();
    } else if (!v && file_.is_open()) {
        file_.flush();
        file_.close();
    }
}

bool AgentDebugLogger::enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.enabled;
}

void AgentDebugLogger::log(LogTag tag, const std::string& summary, const std::string& detail_block) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return;

    std::ostringstream entry;
    entry.imbue(std::locale::classic());
    entry << format_timestamp_now()
          << " [" << std::left << std::setw(11) << log_tag_name(tag) << "] "
          << summary;

    if (!detail_block.empty()) {
        std::istringstream iss(detail_block);
        std::string line;
        while (std::getline(iss, line)) {
            entry << "\n    | " << line;
        }
    }

    const std::string formatted = entry.str();

    if (file_.is_open()) {
        file_ << formatted << "\n";
        file_.flush();
    }

    if (ring_.size() >= cfg_.ring_buffer_size) {
        ring_.pop_front();
    }
    ring_.push_back(formatted);
}

std::vector<std::string> AgentDebugLogger::recent_entries(size_t max_count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ring_.empty() || max_count == 0) return {};
    const size_t n = std::min(max_count, ring_.size());
    const size_t start = ring_.size() - n;
    return std::vector<std::string>(ring_.begin() + static_cast<std::ptrdiff_t>(start), ring_.end());
}

void AgentDebugLogger::clear_ring_buffer() {
    std::lock_guard<std::mutex> lock(mutex_);
    ring_.clear();
}

} // namespace simulacrum::agent
