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

namespace simulacrum::ui {

struct AppInfo {
    std::string title      = "Simulacrum";
    std::string model_info = "Model: -";
};

// Mengembalikan true jika command sudah ditangani oleh aplikasi pemanggil.
using CommandHandler = std::function<bool(const std::string& cmd)>;

class ChatCLI {
public:
    ChatCLI(const AppInfo& info, InputProcessor processor,
            CommandHandler cmd_handler = nullptr);
    ~ChatCLI();

    ChatCLI(const ChatCLI&) = delete;
    ChatCLI& operator=(const ChatCLI&) = delete;

    void run(const std::string& auto_prompt = "");

    void set_strip_thinking(bool v);
    void set_context_size(int size) { context_size_ = size; }
    void request_quit()             { quit_requested_ = true; }

    std::shared_ptr<StatsWidget> stats_widget() const { return stats_widget_; }
    std::shared_ptr<ChatWidget>  chat_widget()  const { return chat_widget_; }
    std::shared_ptr<InputWidget> input_widget() const { return input_widget_; }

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
    ChatState      state_;
    CommandHandler cmd_handler_;
    int            context_size_   = 2048;
    bool           quit_requested_ = false;

    std::shared_ptr<StatsWidget> stats_widget_;
    std::shared_ptr<ChatWidget>  chat_widget_;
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
};

} // namespace simulacrum::ui
