#pragma once
#include "chat-interface/chat_state.hpp"
#include "chat-interface/generation_controller.hpp"
#include "chat-interface/ncurses_guard.hpp"
#include "chat-interface/widgets/chat_widget.hpp"
#include "chat-interface/widgets/input_widget.hpp"
#include "chat-interface/widgets/stats_widget.hpp"
#include "chat-interface/window_manager.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <utility>

namespace simulacrum::ui {

struct AppInfo {
    std::string title      = "Simulacrum";
    std::string model_info = "Model: -";
};

// Mengembalikan true jika command sudah ditangani oleh aplikasi pemanggil.
using CommandHandler = std::function<bool(const std::string& cmd)>;
using IdleTickHandler = std::function<void()>;

class ChatCLI {
public:
    ChatCLI(const AppInfo& info, InputProcessor processor,
            CommandHandler cmd_handler = nullptr);
    ~ChatCLI();

    ChatCLI(const ChatCLI&) = delete;
    ChatCLI& operator=(const ChatCLI&) = delete;

    void run(const std::string& auto_prompt = "", std::function<void()> after_first_render = {});

    // Kunci / buka input user (mis. saat bootstrap & greeting latar belakang)
    void set_input_locked(bool locked, const std::string& reason = "");
    bool is_input_locked() const { return input_locked_; }

    // Called once on the UI thread after rendering, including cancellation/errors.
    // Text excludes UI status markers. True means the final response was rendered.
    using DeliveryHandler = std::function<void(const std::string&, bool)>;
    void set_delivery_handler(DeliveryHandler handler) { delivery_handler_ = std::move(handler); }
    void set_strip_thinking(bool v);
    void set_idle_tick_handler(IdleTickHandler handler, int interval_ms = 250);
    void set_context_size(int size) { context_size_ = size; }
    void request_quit()             { quit_requested_ = true; }

    std::shared_ptr<StatsWidget> stats_widget() const { return stats_widget_; }
    std::shared_ptr<ChatWidget>  chat_widget()  const { return chat_widget_; }
    std::shared_ptr<ChatWidget>  tier2_widget() const { return tier2_widget_; }
    std::shared_ptr<ChatWidget>  tier3_widget() const { return tier3_widget_; }
    std::shared_ptr<InputWidget> input_widget() const { return input_widget_; }

    void add_cognitive_message(const std::string& tier, const std::string& role,
                               const std::string& content);
    void set_cognitive_context(const std::string& tier, const std::string& system_prompt,
                               const std::string& memory, const std::string& input,
                               const std::string& output);

    // Sisipkan blok konteks (rag / memory / tool / doc) tepat sebelum jawaban asisten
    void add_pending_context(const std::string& role, const std::string& content);
    void set_pending_rag_context(const std::string& ctx) { add_pending_context("rag", ctx); }

    void add_message(const std::string& role, const std::string& content);
    void set_last_stats(const InferenceStats& stats);
    void show_error(const std::string& message);
    void add_system_log(const std::string& log_line);
    void add_system_logs(const std::vector<std::string>& logs);
    void clear_messages();

private:
    DeliveryHandler delivery_handler_;
    std::string rendered_text_;
    ChatState      state_;
    IdleTickHandler idle_tick_handler_;
    CommandHandler cmd_handler_;
    int            context_size_   = 2048;
    bool           quit_requested_ = false;
    bool           input_locked_   = false;
    std::string    input_lock_reason_;
    std::string    focused_panel_ = "chat";

    std::shared_ptr<StatsWidget> stats_widget_;
    std::shared_ptr<ChatWidget>  chat_widget_;
    std::shared_ptr<ChatWidget>  tier2_widget_;
    std::shared_ptr<ChatWidget>  tier3_widget_;
    std::shared_ptr<InputWidget> input_widget_;

    std::unique_ptr<NcursesGuard>         ncurses_;
    std::unique_ptr<WindowManager>        windows_;
    std::unique_ptr<GenerationController> gen_;

    int cached_rows_ = 0;
    int cached_cols_ = 0;

    void mount_widgets();
    bool handle_scroll_key(int key);
    void on_generation_done();
    void on_streaming_update();
    void on_log_update();
    void on_resize();
    void process_input(const std::string& raw);
    void handle_command(const std::string& cmd);
    void on_idle_tick();
};

} // namespace simulacrum::ui