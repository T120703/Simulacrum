#include "chat-interface/generation_controller.hpp"
#include <new>
#include <stdexcept>

namespace simulacrum::ui {

GenerationController::GenerationController(ChatState& state, InputProcessor processor)
    : state_(state), processor_(std::move(processor)) {}

GenerationController::~GenerationController() {
    cancel();
    wait_if_running();
}

void GenerationController::wait_if_running() {
    if (thread_.joinable()) thread_.join();
}

void GenerationController::cancel() {
    state_.cancel_requested.store(true, std::memory_order_release);
    if (abort_signal_) {
        abort_signal_->store(true, std::memory_order_relaxed);
    }
}

void GenerationController::start(const std::string& input) {
    wait_if_running();

    finished_.store(false, std::memory_order_release);
    abort_signal_ = std::make_shared<std::atomic<bool>>(false);

    state_.is_generating.store(true, std::memory_order_release);
    state_.generation_done.store(false, std::memory_order_release);
    state_.cancel_requested.store(false, std::memory_order_release);
    state_.pending_response.clear();
    state_.pending_reasoning.clear();
    state_.pending_error.clear();
    state_.pending_stats = InferenceStats{};

    {
        std::lock_guard<std::mutex> lock(state_.streaming_mtx);
        state_.streaming_content.clear();
        state_.streaming_reasoning.clear();
    }
    state_.streaming_dirty.store(false, std::memory_order_release);
    state_.streaming_active.store(true, std::memory_order_release);
    state_.streaming_gen_tokens.store(0, std::memory_order_release);
    state_.streaming_prompt_tokens.store(0, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(state_.log_mtx);
        state_.pending_log_queue.clear();
    }
    state_.log_dirty.store(false, std::memory_order_release);

    auto abort_sig = abort_signal_;
    thread_ = std::thread([this, input, abort_sig]() {
        try {
            InferenceStats stats;
            GenerationCallbacks cb;
            cb.abort_signal = abort_sig;

            cb.on_token = [this](const std::string& piece) {
                state_.streaming_gen_tokens.fetch_add(1, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lock(state_.streaming_mtx);
                    state_.streaming_content += piece;
                }
                state_.streaming_dirty.store(true, std::memory_order_release);
            };

            cb.on_reasoning = [this](const std::string& piece) {
                state_.streaming_gen_tokens.fetch_add(1, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lock(state_.streaming_mtx);
                    state_.streaming_reasoning += piece;
                }
                state_.streaming_dirty.store(true, std::memory_order_release);
            };

            cb.on_prompt_ready = [this](size_t n) {
                state_.streaming_prompt_tokens.store(n, std::memory_order_release);
            };

            cb.on_log = [this](const std::string& line) {
                {
                    std::lock_guard<std::mutex> lock(state_.log_mtx);
                    state_.pending_log_queue.push_back(line);
                }
                state_.log_dirty.store(true, std::memory_order_release);
            };

            std::string response = processor_ ? processor_(input, stats, cb) : std::string{};
            state_.pending_response = std::move(response);
            {
                std::lock_guard<std::mutex> lock(state_.streaming_mtx);
                state_.pending_reasoning = state_.streaming_reasoning;
            }
            state_.pending_stats = stats;
        }
        catch (const std::bad_alloc&) {
            state_.pending_error = "Kehabisan memori (RAM penuh). Coba /clear atau restart.";
        }
        catch (const std::exception& e) {
            state_.pending_error = std::string("Error: ") + e.what();
        }
        catch (...) {
            state_.pending_error = "Error: exception tidak dikenal saat generasi.";
        }
        state_.generation_done.store(true, std::memory_order_release);
    });
}

void GenerationController::finish() {
    if (finished_.exchange(true, std::memory_order_acq_rel)) return;
    wait_if_running();

    if (!state_.pending_error.empty()) {
        state_.error_message = state_.pending_error;
    } else {
        if (!state_.pending_response.empty()) {
            state_.messages.push_back({"assistant", state_.pending_response});
        }
        state_.last_stats = state_.pending_stats;
        state_.has_stats  = true;
        state_.error_message.clear();
    }

    state_.is_generating.store(false, std::memory_order_release);
    state_.generation_done.store(false, std::memory_order_release);
    state_.streaming_active.store(false, std::memory_order_release);
}

} // namespace simulacrum::ui
