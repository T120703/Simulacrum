#pragma once
#include "chat-interface/stats_formatter.hpp"
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace simulacrum::ui {

struct ChatMessage {
    std::string role;
    std::string content;
};

struct ChatState {
    std::vector<ChatMessage> messages;
    std::string              error_message;

    InferenceStats last_stats;
    bool           has_stats = false;

    std::atomic<bool> is_generating{false};
    std::atomic<bool> generation_done{false};
    std::atomic<bool> cancel_requested{false};

    std::mutex          streaming_mtx;
    std::string         streaming_content;
    std::string         streaming_reasoning;
    std::atomic<bool>   streaming_dirty{false};
    std::atomic<bool>   streaming_active{false};
    std::atomic<size_t> streaming_gen_tokens{0};
    std::atomic<size_t> streaming_prompt_tokens{0};
    bool                strip_thinking = true;

    std::mutex               log_mtx;
    std::vector<std::string> pending_log_queue;
    std::atomic<bool>        log_dirty{false};

    std::string              pending_response;
    std::string              pending_reasoning;
    std::vector<ChatMessage> pending_context_blocks;
    InferenceStats           pending_stats;
    std::string              pending_error;
};

} // namespace simulacrum::ui
