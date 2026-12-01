#pragma once
#include "chat-interface/chat_state.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace simulacrum::ui {

struct GenerationCallbacks {
    std::function<void(const std::string& piece)> on_token;
    std::function<void(const std::string& piece)> on_reasoning;
    std::function<void(size_t prompt_tokens)>     on_prompt_ready;
    std::function<void(const std::string& log)>   on_log;
    std::shared_ptr<std::atomic<bool>>            abort_signal;
};

using InputProcessor = std::function<std::string(
    const std::string& input,
    InferenceStats& stats,
    const GenerationCallbacks& callbacks)>;

class GenerationController {
public:
    GenerationController(ChatState& state, InputProcessor processor);
    ~GenerationController();

    GenerationController(const GenerationController&) = delete;
    GenerationController& operator=(const GenerationController&) = delete;

    void start(const std::string& input);
    void cancel();
    void finish();

    bool is_running() const { return state_.is_generating.load(std::memory_order_acquire); }
    void wait_if_running();

private:
    ChatState&                         state_;
    InputProcessor                     processor_;
    std::thread                        thread_;
    std::shared_ptr<std::atomic<bool>> abort_signal_;
    std::atomic<bool>                  finished_{false};
};

} // namespace simulacrum::ui
