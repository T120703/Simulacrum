#include "chat-interface/chat_cli.hpp"
#include <chrono>
#include "chat-interface/layout_presets.hpp"
#include "chat-interface/text_utils.hpp"
#include "chat-interface/ui_constants.hpp"
#include <ncurses.h>
#include <sstream>

namespace simulacrum::ui {

ChatCLI::ChatCLI(const AppInfo& info, InputProcessor processor, CommandHandler cmd_handler)
    : cmd_handler_(std::move(cmd_handler)) {
    ncurses_     = std::make_unique<NcursesGuard>();
    windows_     = std::make_unique<WindowManager>(presets::cognitive_chat());
    cached_rows_ = LINES;
    cached_cols_ = COLS;

    stats_widget_ = std::make_shared<StatsWidget>("stats");
    chat_widget_  = std::make_shared<ChatWidget>("chat");
    tier2_widget_ = std::make_shared<ChatWidget>("tier2");
    tier3_widget_ = std::make_shared<ChatWidget>("tier3");
    input_widget_ = std::make_shared<InputWidget>("input");

    tier2_widget_->add_message("system", "Menunggu aktivitas Tier 2");
    tier3_widget_->add_message("system", "Menunggu aktivitas Tier 3");

    chat_widget_->set_show_thinking(!state_.strip_thinking);

    stats_widget_->set_slot("log",     "", 0, 0, 0);
    stats_widget_->set_slot("model",   info.model_info, 0, 0, 1);
    stats_widget_->set_slot("metrics", StatsFormatter::format_status_line(InferenceStats{}), 0, 0, 2);

    gen_ = std::make_unique<GenerationController>(state_, std::move(processor));

    input_widget_->set_key_callback([this](int key, bool is_key_code) -> bool {
        if (is_key_code && handle_scroll_key(key)) {
            if (focused_panel_ == "tier2") tier2_widget_->render();
            else if (focused_panel_ == "tier3") tier3_widget_->render();
            else chat_widget_->render();
            return true;
        }
        return false;
    });

    input_widget_->set_change_callback([this](const std::string& buffer) {
        if (!buffer.empty() && buffer[0] == '/') {
            if (input_widget_->input_state() != InputState::Command) {
                input_widget_->set_state(InputState::Command);
            }
        } else if (input_widget_->input_state() == InputState::Command) {
            input_widget_->set_state(InputState::Idle);
        }
    });

    input_widget_->set_resize_callback([this]() { on_resize(); });
    input_widget_->set_idle_tick_callback([this]() { on_idle_tick(); }, 250);
}

ChatCLI::~ChatCLI() {
    if (gen_) {
        gen_->cancel();
        gen_->wait_if_running();
    }
}

void ChatCLI::set_strip_thinking(bool v) {
    state_.strip_thinking = v;
    if (chat_widget_) chat_widget_->set_show_thinking(!v);
}

void ChatCLI::mount_widgets() {
    if (WINDOW* stats_win = windows_->stats_win()) {
        stats_widget_->mount(stats_win, windows_->get_rect("stats"));
    }
    if (WINDOW* chat_pad = windows_->chat_pad()) {
        chat_widget_->mount(chat_pad, windows_->get_rect("chat"));
    }
    if (WINDOW* tier2_win = windows_->get_window("tier2")) {
        tier2_widget_->mount(tier2_win, windows_->get_rect("tier2"));
    }
    if (WINDOW* tier3_win = windows_->get_window("tier3")) {
        tier3_widget_->mount(tier3_win, windows_->get_rect("tier3"));
    }
    if (WINDOW* input_win = windows_->input_win()) {
        input_widget_->mount(input_win, windows_->get_rect("input"));
    }
}

bool ChatCLI::handle_scroll_key(int key) {
    if (key == KEY_F(1)) {
        focused_panel_ = "chat";
        tier2_widget_->set_focused(false);
        tier3_widget_->set_focused(false);
        tier2_widget_->render();
        tier3_widget_->render();
        return true;
    }
    if (key == KEY_F(2)) {
        focused_panel_ = "tier2";
        tier2_widget_->set_focused(true);
        tier3_widget_->set_focused(false);
        tier2_widget_->render();
        tier3_widget_->render();
        return true;
    }
    if (key == KEY_F(3)) {
        focused_panel_ = "tier3";
        tier2_widget_->set_focused(false);
        tier3_widget_->set_focused(true);
        tier2_widget_->render();
        tier3_widget_->render();
        return true;
    }

    auto widget = focused_panel_ == "tier2" ? tier2_widget_
                : focused_panel_ == "tier3" ? tier3_widget_ : chat_widget_;
    const int page = std::max(1, (focused_panel_ == "chat" ? windows_->chat_height() :
                                  windows_->get_rect(focused_panel_).height) - 2);
    switch (key) {
        case KEY_PPAGE: widget->scroll_up(page);     return true;
        case KEY_NPAGE: widget->scroll_down(page);   return true;
        case KEY_UP:    widget->scroll_up(1);        return true;
        case KEY_DOWN:  widget->scroll_down(1);      return true;
        case KEY_HOME:  widget->scroll_to_top();     return true;
        case KEY_END:   widget->scroll_to_bottom();  return true;
        default:        return false;
    }
}

void ChatCLI::on_resize() {
    windows_->handle_resize();
    if (!windows_->chat_pad()) return;
    cached_rows_ = LINES;
    cached_cols_ = COLS;
    mount_widgets();
    stats_widget_->render();
    chat_widget_->render();
    tier2_widget_->render();
    tier3_widget_->render();
    input_widget_->render();
}

void ChatCLI::on_generation_done() {
    gen_->finish();
    windows_->ensure_input_window();

    // Sisipkan blok konteks (rag/memory/tool) tepat sebelum jawaban asisten
    for (const auto& ctx : state_.pending_context_blocks) {
        if (!ctx.content.empty()) {
            chat_widget_->insert_message_before_last(ctx.role, ctx.content, color::SYSTEM, A_DIM);
        }
    }
    state_.pending_context_blocks.clear();

    if (!state_.pending_error.empty()) {
        chat_widget_->cancel_streaming();
        chat_widget_->add_message("error", state_.pending_error, color::ERROR, A_BOLD);
    } else {
        const bool cancelled = state_.cancel_requested.load(std::memory_order_acquire);
        std::string final_text = state_.pending_response;

        if (!cancelled && final_text.empty() && state_.pending_reasoning.empty()) {
            // Intentional silence (NoReply) atau balasan ditunda (DeferReply):
            // hapus placeholder streaming agar tidak tampil "Asisten: " kosong.
            chat_widget_->cancel_streaming();
        } else {
            if (cancelled) {
                final_text = final_text.empty() ? "[Dibatalkan]" : (final_text + " [Dibatalkan]");
            }
            chat_widget_->set_last_streaming_body(final_text, state_.pending_reasoning);
            chat_widget_->finalize_streaming();
        }
    }

    if (state_.has_stats) {
        stats_widget_->update_slot("metrics", StatsFormatter::format_status_line(state_.last_stats));
    }
    stats_widget_->update_slot("log", "");
    stats_widget_->render();
    chat_widget_->render();

    input_widget_->set_state(InputState::Idle);
    input_widget_->render();
    if (delivery_handler_) {
        const bool complete = state_.pending_error.empty() && !state_.cancel_requested.load()
                              && !state_.pending_response.empty();
        if (state_.pending_error.empty() && !state_.pending_response.empty())
            rendered_text_ = state_.pending_response;
        delivery_handler_(rendered_text_, complete);
    }
}

void ChatCLI::on_streaming_update() {
    if (LINES != cached_rows_ || COLS != cached_cols_) {
        on_resize();
    }

    std::string content;
    std::string reasoning;
    {
        std::lock_guard<std::mutex> lock(state_.streaming_mtx);
        content   = state_.streaming_content;
        reasoning = state_.streaming_reasoning;
    }

    if (chat_widget_->has_streaming()) {
        if (delivery_handler_) rendered_text_ = content;
        chat_widget_->set_last_streaming_body(content, reasoning);
    }

    const size_t gen_tok = state_.streaming_gen_tokens.load(std::memory_order_relaxed);
    const size_t p_tok   = state_.streaming_prompt_tokens.load(std::memory_order_relaxed);
    if (gen_tok > 0 || p_tok > 0) {
        const double ctx_pct = context_size_ > 0
            ? (100.0 * static_cast<double>(p_tok + gen_tok) / static_cast<double>(context_size_))
            : 0.0;
        std::ostringstream metrics;
        metrics << "ctx: " << static_cast<int>(ctx_pct) << "% | "
                << "prompt: " << p_tok << " tok | "
                << "gen: " << gen_tok << " tok...";
        stats_widget_->update_slot("metrics", metrics.str());
        stats_widget_->render();
    }

    chat_widget_->render();
    tier2_widget_->render();
    tier3_widget_->render();
}

void ChatCLI::on_log_update() {
    std::vector<std::string> logs;
    {
        std::lock_guard<std::mutex> lock(state_.log_mtx);
        logs.swap(state_.pending_log_queue);
    }
    if (!logs.empty()) {
        stats_widget_->update_slot("log", text::strip_ansi(logs.back()));
        stats_widget_->render();
    }
}

void ChatCLI::handle_command(const std::string& cmd) {
    if (cmd_handler_ && cmd_handler_(cmd)) {
        return;
    }
    if (cmd == "/quit" || cmd == "/exit") {
        quit_requested_ = true;
        return;
    }
    if (cmd == "/help") {
        state_.error_message.clear();
        add_message("system",
            "Perintah: /quit (keluar), /clear (bersihkan riwayat), /help (bantuan)\n"
            "Scroll chat utama: ↑↓, PgUp/PgDn, Home/End.\n"
            "Panel kognitif: F1=chat, F2=Tier 2, F3=Tier 3; gunakan ↑↓, PgUp/PgDn, Home/End untuk scroll panel aktif.\n"
            "Saat generate: Ctrl-C / ESC untuk membatalkan, scroll & resize tetap aktif.");
        return;
    }
    if (cmd == "/clear") {
        clear_messages();
        return;
    }
    show_error("Perintah tidak dikenal: " + cmd);
}

void ChatCLI::process_input(const std::string& raw_input) {
    std::string input = raw_input;
    const size_t start = input.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return;
    const size_t end = input.find_last_not_of(" \t\r\n");
    input = input.substr(start, end - start + 1);
    if (input.empty()) return;

    if (input[0] == '/') {
        handle_command(input);
        return;
    }

    state_.messages.push_back({"user", input});
    chat_widget_->add_message("user", input, color::USER, A_BOLD);
    chat_widget_->add_message("assistant", "", color::ASSISTANT, 0, true);
    chat_widget_->scroll_to_bottom();
    chat_widget_->render();

    stats_widget_->update_slot("log", "");
    stats_widget_->render();

    input_widget_->set_state(InputState::Generating);
    input_widget_->render();

    rendered_text_.clear();
    gen_->start(input);

    while (state_.is_generating.load(std::memory_order_acquire)) {
        // Tetap layani scroll, resize, dan Ctrl-C / ESC selama generasi
        int ret = ERR;
        wint_t ch = 0;
        while (input_widget_->poll_key(ret, ch)) {
            const bool is_key_code = (ret == KEY_CODE_YES);
            const int ikey = static_cast<int>(ch);
            if (is_key_code && ikey == KEY_RESIZE) {
                on_resize();
            } else if (is_key_code && handle_scroll_key(ikey)) {
                if (focused_panel_ == "tier2") tier2_widget_->render();
                else if (focused_panel_ == "tier3") tier3_widget_->render();
                else chat_widget_->render();
            } else if (!is_key_code && (ikey == key::CTRL_C || ikey == key::ESC)) {
                gen_->cancel();
                stats_widget_->update_slot("log", "Membatalkan generasi...");
                stats_widget_->render();
            }
        }

        if (LINES != cached_rows_ || COLS != cached_cols_) {
            on_resize();
        }

        if (state_.streaming_dirty.exchange(false, std::memory_order_acq_rel)) {
            on_streaming_update();
        }
        if (state_.log_dirty.exchange(false, std::memory_order_acq_rel)) {
            on_log_update();
        }
        if (state_.generation_done.load(std::memory_order_acquire)) {
            on_generation_done();
            break;
        }

        napms(timing::INPUT_POLL_INTERVAL_MS);
    }
}

void ChatCLI::set_input_locked(bool locked, const std::string& reason) {
    if (input_locked_ && !locked) {
        // Abaikan ketikan yang masuk selama input terkunci.
        flushinp();
    }
    input_locked_      = locked;
    input_lock_reason_ = reason;
    if (!input_widget_) return;

    if (locked) {
        input_widget_->set_disabled_text(reason);
        input_widget_->set_state(InputState::Disabled);
    } else if (!state_.is_generating.load(std::memory_order_acquire)) {
        input_widget_->set_state(InputState::Idle);
    }
    if (input_widget_->is_mounted()) {
        input_widget_->render();
    }
}

void ChatCLI::run(const std::string& auto_prompt, std::function<void()> after_first_render) {
    const int stats_h = std::max(1, static_cast<int>(stats_widget_->slot_count()));
    windows_->set_layout(presets::cognitive_chat(stats_h));
    mount_widgets();

    stats_widget_->render();
    chat_widget_->render();
    tier2_widget_->render();
    tier3_widget_->render();
    if (input_locked_) {
        input_widget_->set_disabled_text(input_lock_reason_);
        input_widget_->set_state(InputState::Disabled);
    } else {
        input_widget_->set_state(InputState::Idle);
    }
    input_widget_->render();
    curs_set(input_locked_ ? 0 : 1);

    bool auto_submitted = false;
    quit_requested_ = false;

    if (after_first_render) {
        doupdate();
        after_first_render();
    }

    while (!quit_requested_) {
        std::string input;

        if (!auto_prompt.empty() && !auto_submitted) {
            // Jika input masih dikunci (bootstrap belum selesai), tunggu via idle tick
            auto last_tick = std::chrono::steady_clock::now();
            while (input_locked_ && !quit_requested_) {
                int ret = ERR;
                wint_t ch = 0;
                while (input_widget_->poll_key(ret, ch)) {
                    const bool is_key_code = (ret == KEY_CODE_YES);
                    const int ikey = static_cast<int>(ch);
                    if (is_key_code && ikey == KEY_RESIZE) {
                        on_resize();
                    } else if (is_key_code && handle_scroll_key(ikey)) {
                        if (focused_panel_ == "tier2") tier2_widget_->render();
                        else if (focused_panel_ == "tier3") tier3_widget_->render();
                        else chat_widget_->render();
                    } else if (!is_key_code && (ikey == key::CTRL_C || ikey == key::CTRL_D)) {
                        quit_requested_ = true;
                        break;
                    }
                }
                if (quit_requested_) break;
                const auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick).count() >= 80) {
                    last_tick = now;
                    on_idle_tick();
                }
                napms(timing::INPUT_POLL_INTERVAL_MS);
            }
            if (quit_requested_) break;
            input = auto_prompt;
            auto_submitted = true;
        } else {
            InputReadResult res = input_widget_->read();
            if (res.status == InputReadStatus::Interrupted ||
                res.status == InputReadStatus::NotMounted) {
                quit_requested_ = true;
                break;
            }
            input = std::move(res.text);
        }

        if (!input.empty()) {
            process_input(input);
            if (!auto_prompt.empty()) {
                napms(timing::AUTO_EXIT_DELAY_MS);
                quit_requested_ = true;
            }
        }
    }

    gen_->cancel();
    gen_->wait_if_running();
}

void ChatCLI::add_cognitive_message(const std::string& tier, const std::string& role,
                                    const std::string& content) {
    auto widget = tier == "tier2" ? tier2_widget_ : tier == "tier3" ? tier3_widget_ : nullptr;
    if (!widget || content.empty()) return;
    widget->add_message(role, content);
    widget->render();
}

void ChatCLI::set_cognitive_context(const std::string& tier, const std::string& system_prompt,
                                    const std::string& memory, const std::string& input,
                                    const std::string& output) {
    auto widget = tier == "tier2" ? tier2_widget_ : tier == "tier3" ? tier3_widget_ : nullptr;
    if (!widget) return;
    widget->clear();
    if (!system_prompt.empty()) widget->add_message("system_prompt", system_prompt);
    widget->add_message("memory", memory.empty() ? "(tidak ada blok memori eksplisit)" : memory);
    widget->add_message("input", input.empty() ? "(kosong)" : input);
    widget->add_message("output", output.empty() ? "(menunggu hasil inferensi)" : output);
    widget->render();
}

void ChatCLI::add_pending_context(const std::string& role, const std::string& content) {
    if (!content.empty()) {
        state_.pending_context_blocks.push_back({role, content});
    }
}

void ChatCLI::add_message(const std::string& role, const std::string& content) {
    state_.messages.push_back({role, content});
    chat_widget_->add_message(role, content);
    chat_widget_->render();
    tier2_widget_->render();
    tier3_widget_->render();
}

void ChatCLI::set_last_stats(const InferenceStats& stats) {
    state_.last_stats = stats;
    state_.has_stats  = true;
    stats_widget_->update_slot("metrics", StatsFormatter::format_status_line(stats));
    stats_widget_->render();
}

void ChatCLI::show_error(const std::string& message) {
    state_.error_message = message;
    chat_widget_->add_message("error", message, color::ERROR, A_BOLD);
    chat_widget_->render();
    tier2_widget_->render();
    tier3_widget_->render();
}

void ChatCLI::add_system_log(const std::string& log_line) {
    stats_widget_->update_slot("log", text::strip_ansi(log_line));
    stats_widget_->render();
}

void ChatCLI::add_system_logs(const std::vector<std::string>& logs) {
    if (!logs.empty()) add_system_log(logs.back());
}

void ChatCLI::clear_messages() {
    state_.messages.clear();
    state_.error_message.clear();
    state_.has_stats = false;
    chat_widget_->clear();
    stats_widget_->update_slot("log", "");
    stats_widget_->update_slot("metrics", StatsFormatter::format_status_line(InferenceStats{}));
    stats_widget_->render();
}

void ChatCLI::set_idle_tick_handler(IdleTickHandler handler, int interval_ms) {
    idle_tick_handler_ = std::move(handler);
    if (input_widget_) {
        input_widget_->set_idle_tick_callback([this]() { on_idle_tick(); }, interval_ms);
    }
}

void ChatCLI::on_idle_tick() {
    if (LINES != cached_rows_ || COLS != cached_cols_) {
        on_resize();
    }
    const bool had_handler = static_cast<bool>(idle_tick_handler_);
    if (had_handler) {
        idle_tick_handler_();
    }
    if (had_handler || (stats_widget_ && stats_widget_->has_streaming_slots())) {
        stats_widget_->render();
        input_widget_->render();
    }
}

} // namespace simulacrum::ui