// modules/runtime-engine/include/runtime-engine/generation_request.hpp
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <map>
#include <atomic>
#include <memory>
#include <optional>

namespace simulacrum::engine {

struct GenerationRequest {
    std::string session_id;

    std::string prompt;

    int32_t max_tokens = 256;
    std::vector<std::string> stop_strings;
    std::string grammar_gbnf;
    std::string grammar_root = "root";
    std::vector<std::string> banned_tokens;

    struct ChatMessage {
        struct ToolCall {
            std::string name;
            std::string arguments;
            std::string id;
        };
        std::string role;
        std::string content;
        std::string reasoning_content;
        std::string tool_name;
        std::string tool_call_id;
        std::vector<ToolCall> tool_calls;
    };
    struct ChatTool {
        std::string name;
        std::string description;
        std::string parameters = "{}";
    };
    std::vector<ChatMessage> messages;
    std::vector<ChatTool> tools;
    std::string tool_choice = "auto";
    bool parallel_tool_calls = false;
    std::map<std::string, std::string> chat_template_kwargs;
    std::string continue_final_message = "none";
    bool force_pure_content = false;

    std::function<void(const std::string& piece)> on_token;
    std::function<void(const std::string& log)> on_log;
    std::function<void(size_t prompt_tokens)> on_prompt_ready;

    // Callback khusus saat model berada dalam fase penalaran (blok thinking).
    std::function<void(const std::string& piece)> on_reasoning;

    bool strip_thinking = true;

    // Fleksibilitas: Izinkan override sampler per-request (tanpa perlu reload file JSON)
    std::optional<float>    temperature_override;
    std::optional<float>    top_p_override;
    std::optional<int32_t>  top_k_override;

    // Controls how much prior KV state is retained before this generation.
    // anchor_turn=0 clears all KV; positive values retain tokens before that
    // 1-based user turn. Positive anchors require chat messages.
    bool reset_generate = true;
    uint32_t anchor_turn = 0;

    // Internal signal untuk menghentikan proses generasi di tengah jalan
    std::shared_ptr<std::atomic<bool>> abort_signal = nullptr;

    // Prefill only the stable tokens before anchor_turn, leaving KV ready for chat.
    bool prepare_prefix_only = false;

    bool valid() const {
        return !prompt.empty() || !messages.empty();
    }
};

} // namespace simulacrum::engine
