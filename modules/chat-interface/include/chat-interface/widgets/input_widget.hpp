#pragma once
#include "chat-interface/text_utils.hpp"
#include "chat-interface/ui_constants.hpp"
#include "chat-interface/widgets/widget.hpp"
#include <algorithm>
#include <cwctype>
#include <chrono>
#include <functional>
#include <string>

namespace simulacrum::ui {

enum class InputState {
    Idle,
    Generating,
    Command,
    Disabled
};

enum class InputReadStatus {
    Submitted,
    Interrupted, // Ctrl-C / Ctrl-D
    NotMounted
};

struct InputReadResult {
    InputReadStatus status = InputReadStatus::Submitted;
    std::string     text;
};

class InputWidget : public Widget {
public:
    using KeyCallback    = std::function<bool(int key, bool is_key_code)>;
    using SubmitCallback = std::function<void(const std::string&)>;
    using ChangeCallback = std::function<void(const std::string&)>;

    explicit InputWidget(std::string name = "input")
        : name_(std::move(name)) {}

    void mount(WINDOW* win, const WindowRect& rect) override {
        win_  = win;
        rect_ = rect;
        if (win_) {
            keypad(win_, TRUE);
            nodelay(win_, TRUE);
        }
    }

    void unmount() override { win_ = nullptr; }

    void resize(const WindowRect& new_rect) override {
        rect_ = new_rect;
    }

    void render() override {
        if (!win_ || !visible_) return;
        render_input();
    }

    void refresh() override {
        if (win_) wrefresh(win_);
    }

    void set_state(InputState state) { input_state_ = state; }
    InputState input_state() const { return input_state_; }

    void set_hint(const std::string& hint) { hint_ = hint; }

    void set_buffer(const std::string& text) {
        buffer_     = text;
        cursor_pos_ = buffer_.size();
    }

    const std::string& get_buffer() const { return buffer_; }

    void clear_buffer() {
        buffer_.clear();
        cursor_pos_ = 0;
    }

    void set_cursor_pos(size_t pos) { cursor_pos_ = std::min(pos, buffer_.size()); }
    size_t cursor_pos() const { return cursor_pos_; }

    void set_key_callback(KeyCallback cb)                 { key_callback_    = std::move(cb); }
    void set_submit_callback(SubmitCallback cb)           { submit_callback_ = std::move(cb); }
    void set_change_callback(ChangeCallback cb)           { change_callback_ = std::move(cb); }
    void set_resize_callback(std::function<void()> cb)    { resize_callback_ = std::move(cb); }
    void set_idle_tick_callback(std::function<void()> cb, int interval_ms = 250) {
        idle_tick_callback_    = std::move(cb);
        idle_tick_interval_ms_ = std::max(50, interval_ms);
    }

    void set_disabled_text(const std::string& text) {
        disabled_text_ = text.empty() ? "[Input disabled]" : text;
    }

    // Non-blocking poll untuk dipakai saat generasi berlangsung (scroll / resize / cancel)
    bool poll_key(int& ret_out, wint_t& ch_out) {
        if (!win_) return false;
        ret_out = wget_wch(win_, &ch_out);
        return ret_out != ERR;
    }

    InputReadResult read() {
        if (!win_) return {InputReadStatus::NotMounted, ""};
        if (input_state_ == InputState::Generating) {
            return {InputReadStatus::Submitted, ""};
        }

        render_input();
        auto last_tick = std::chrono::steady_clock::now();

        while (true) {
            wint_t ch = 0;
            int ret = wget_wch(win_, &ch);

            if (ret == ERR) {
                if (idle_tick_callback_) {
                    const auto now = std::chrono::steady_clock::now();
                    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - last_tick).count();
                    if (elapsed >= idle_tick_interval_ms_) {
                        last_tick = now;
                        idle_tick_callback_();
                    }
                }
                napms(timing::INPUT_POLL_INTERVAL_MS);
                continue;
            }

            const bool is_key_code = (ret == KEY_CODE_YES);
            if (is_key_code && static_cast<int>(ch) == KEY_RESIZE) {
                if (resize_callback_) resize_callback_();
                continue;
            }

            if (!is_key_code && (static_cast<int>(ch) == key::CTRL_C ||
                                 (static_cast<int>(ch) == key::CTRL_D && buffer_.empty()))) {
                clear_buffer();
                return {InputReadStatus::Interrupted, ""};
            }

            const bool keep_reading = handle_key(ch, is_key_code);
            if (!keep_reading) {
                std::string result = buffer_;
                if (submit_callback_) submit_callback_(result);
                clear_buffer();
                if (input_state_ == InputState::Command) {
                    input_state_ = InputState::Idle;
                }
                return {InputReadStatus::Submitted, std::move(result)};
            }

            render_input();
        }
    }

    std::string name() const override { return name_; }
    WidgetState state() const override { return WidgetState::Idle; }
    bool is_interactive() const override { return input_state_ != InputState::Disabled; }

private:
    void render_input() {
        if (!win_ || !rect_.valid()) return;
        werase(win_);

        int cursor_x = 0;
        switch (input_state_) {
            case InputState::Idle:       render_editable("> ", color::USER, cursor_x); break;
            case InputState::Command:    render_editable("> ", color::SYSTEM, cursor_x); break;
            case InputState::Generating: render_generating(cursor_x); break;
            case InputState::Disabled:   render_disabled(cursor_x); break;
        }

        cursor_x = std::max(0, std::min(cursor_x, std::max(0, rect_.width - 1)));
        wmove(win_, 0, cursor_x);
        wrefresh(win_);

        curs_set((input_state_ != InputState::Disabled &&
                  input_state_ != InputState::Generating) ? 1 : 0);
    }

    void render_editable(const std::string& prompt, int prompt_color, int& cursor_x) {
        const int prompt_w = text::utf8_display_width(prompt);
        if (has_colors()) wattron(win_, COLOR_PAIR(prompt_color) | A_BOLD);
        mvwaddstr(win_, 0, 0, prompt.c_str());
        if (has_colors()) wattroff(win_, COLOR_PAIR(prompt_color) | A_BOLD);

        const int avail_w = std::max(1, rect_.width - prompt_w - 1);

        if (buffer_.empty()) {
            const std::string h = text::utf8_truncate_to_width(hint_, avail_w);
            wattron(win_, A_DIM);
            waddstr(win_, h.c_str());
            wattroff(win_, A_DIM);
            cursor_x = prompt_w;
            return;
        }

        // Horizontal scroll jika kursor melewati lebar terminal
        const int cursor_col = text::utf8_display_width(buffer_.substr(0, cursor_pos_));
        size_t view_start = 0;
        int skipped_w = 0;
        if (cursor_col > avail_w) {
            const int target_skip = cursor_col - avail_w;
            while (view_start < cursor_pos_ && skipped_w < target_skip) {
                size_t next = text::utf8_next_char_pos(buffer_, view_start);
                skipped_w += text::utf8_display_width(buffer_.substr(view_start, next - view_start));
                view_start = next;
            }
        }

        const std::string visible = text::utf8_truncate_to_width(buffer_.substr(view_start), avail_w + 1);
        waddstr(win_, visible.c_str());
        cursor_x = prompt_w + std::max(0, cursor_col - skipped_w);
    }

    void render_generating(int& cursor_x) {
        std::string status = "⏳ Generating... (Ctrl-C batal, ↑↓ scroll)";
        if (!hint_.empty()) status += " [" + hint_ + "]";
        const std::string line = text::utf8_truncate_to_width(status, rect_.width);
        wattron(win_, A_DIM);
        mvwaddstr(win_, 0, 0, line.c_str());
        wattroff(win_, A_DIM);
        cursor_x = 0;
    }

    void render_disabled(int& cursor_x) {
        const std::string line = text::utf8_truncate_to_width(disabled_text_, rect_.width);
        wattron(win_, A_DIM);
        mvwaddstr(win_, 0, 0, line.c_str());
        wattroff(win_, A_DIM);
        cursor_x = 0;
    }

    bool handle_key(wint_t ch, bool is_key_code) {
        const int ikey = static_cast<int>(ch);
        if (key_callback_ && key_callback_(ikey, is_key_code)) {
            return true;
        }

        if (input_state_ == InputState::Generating || input_state_ == InputState::Disabled) {
            return true;
        }

        if (is_key_code) {
            if (ikey == KEY_ENTER) return false;
            if (ikey == KEY_BACKSPACE) {
                erase_before_cursor();
                return true;
            }
            if (ikey == KEY_DC) {
                erase_at_cursor();
                return true;
            }
            if (ikey == KEY_LEFT) {
                cursor_pos_ = text::utf8_prev_char_pos(buffer_, cursor_pos_);
                return true;
            }
            if (ikey == KEY_RIGHT) {
                cursor_pos_ = text::utf8_next_char_pos(buffer_, cursor_pos_);
                return true;
            }
            if (ikey == KEY_HOME) {
                cursor_pos_ = 0;
                return true;
            }
            if (ikey == KEY_END) {
                cursor_pos_ = buffer_.size();
                return true;
            }
            return true;
        }

        // Non-key-code (karakter biasa & kontrol)
        if (ikey == '\n' || ikey == '\r') return false;
        if (ikey == key::BACKSPACE || ikey == key::BACKSPACE_ALT) {
            erase_before_cursor();
            return true;
        }
        if (ikey == key::ESC) {
            clear_buffer();
            if (change_callback_) change_callback_(buffer_);
            return true;
        }

        if (ch >= 32 && (ch < 127 || std::iswprint(ch))) {
            std::string utf8 = text::wint_to_utf8(ch);
            if (!utf8.empty()) {
                buffer_.insert(cursor_pos_, utf8);
                cursor_pos_ += utf8.size();
                if (change_callback_) change_callback_(buffer_);
            }
        }
        return true;
    }

    void erase_before_cursor() {
        if (cursor_pos_ == 0 || buffer_.empty()) return;
        const size_t prev = text::utf8_prev_char_pos(buffer_, cursor_pos_);
        buffer_.erase(prev, cursor_pos_ - prev);
        cursor_pos_ = prev;
        if (change_callback_) change_callback_(buffer_);
    }

    void erase_at_cursor() {
        if (cursor_pos_ >= buffer_.size()) return;
        const size_t next = text::utf8_next_char_pos(buffer_, cursor_pos_);
        buffer_.erase(cursor_pos_, next - cursor_pos_);
        if (change_callback_) change_callback_(buffer_);
    }

    std::string           name_;
    InputState            input_state_ = InputState::Idle;
    std::string           hint_        = "Ketik pesan atau /help...";
    std::string           disabled_text_ = "[Input disabled]";
    std::string           buffer_;
    size_t                cursor_pos_  = 0;
    KeyCallback           key_callback_;
    SubmitCallback        submit_callback_;
    ChangeCallback        change_callback_;
    std::function<void()> resize_callback_;
    std::function<void()> idle_tick_callback_;
    int                   idle_tick_interval_ms_ = 250;
};

} // namespace simulacrum::ui
