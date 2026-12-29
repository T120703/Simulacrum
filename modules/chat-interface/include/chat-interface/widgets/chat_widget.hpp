#pragma once
#include "chat-interface/text_utils.hpp"
#include "chat-interface/ui_constants.hpp"
#include "chat-interface/widgets/widget.hpp"
#include <algorithm>
#include <chrono>
#include <iterator>
#include <string>
#include <vector>

namespace simulacrum::ui {

struct ChatWidgetMessage {
    std::string role;
    std::string content;
    std::string reasoning;
    int         color_pair   = 0;
    int         attr         = 0;
    bool        is_streaming = false;
};

class ChatWidget : public Widget {
public:
    explicit ChatWidget(std::string name = "chat")
        : name_(std::move(name)) {}

    void mount(WINDOW* win, const WindowRect& rect) override {
        win_  = win;
        rect_ = rect;
        if (auto_scroll_) {
            scroll_pos_ = max_scroll();
        } else {
            scroll_pos_ = std::min(scroll_pos_, max_scroll());
        }
    }

    void unmount() override { win_ = nullptr; }

    void resize(const WindowRect& new_rect) override {
        rect_ = new_rect;
    }

    void render() override {
        if (!win_ || !visible_) return;
        render_chat();
    }

    void refresh() override {
        if (!win_ || !rect_.valid()) return;
        if (name_ == "tier2" || name_ == "tier3") {
            wrefresh(win_);
        } else {
            prefresh(win_, scroll_pos_, 0,
                     rect_.y, rect_.x,
                     rect_.y + rect_.height - 1,
                     rect_.x + rect_.width - 1);
        }
    }

    void set_show_thinking(bool show) { show_thinking_ = show; }
    bool show_thinking() const { return show_thinking_; }
    void set_focused(bool focused) { focused_ = focused; }
    void set_panel_title(std::string title) { panel_title_ = std::move(title); }
    const std::string& panel_title() const { return panel_title_; }

    void add_message(const std::string& role,
                     const std::string& content,
                     int color_pair = 0,
                     int attr = 0,
                     bool streaming = false) {
        ChatWidgetMessage msg;
        msg.role         = role;
        msg.content      = content;
        msg.color_pair   = color_pair;
        msg.attr         = attr;
        msg.is_streaming = streaming;
        messages_.push_back(std::move(msg));

        if (streaming) {
            streaming_active_ = true;
            streaming_start_  = std::chrono::steady_clock::now();
        }
    }

    void insert_message_before_last(const std::string& role,
                                    const std::string& content,
                                    int color_pair = color::SYSTEM,
                                    int attr = A_DIM) {
        ChatWidgetMessage msg;
        msg.role         = role;
        msg.content      = content;
        msg.color_pair   = color_pair;
        msg.attr         = attr;
        msg.is_streaming = false;

        if (messages_.empty()) {
            messages_.push_back(std::move(msg));
        } else {
            messages_.insert(messages_.end() - 1, std::move(msg));
        }
    }

    bool append_to_last(const std::string& text) {
        for (auto it = messages_.rbegin(); it != messages_.rend(); ++it) {
            if (it->is_streaming) {
                it->content += text;
                return true;
            }
        }
        return false;
    }

    bool append_reasoning_to_last(const std::string& text) {
        for (auto it = messages_.rbegin(); it != messages_.rend(); ++it) {
            if (it->is_streaming) {
                it->reasoning += text;
                return true;
            }
        }
        return false;
    }

    bool set_last_streaming_body(const std::string& content, const std::string& reasoning) {
        for (auto it = messages_.rbegin(); it != messages_.rend(); ++it) {
            if (it->is_streaming) {
                it->content   = content;
                it->reasoning = reasoning;
                return true;
            }
        }
        return false;
    }

    void finalize_streaming() {
        for (auto& msg : messages_) {
            msg.is_streaming = false;
        }
        streaming_active_ = false;
    }

    bool cancel_streaming() {
        for (auto it = messages_.rbegin(); it != messages_.rend(); ++it) {
            if (it->is_streaming) {
                messages_.erase(std::next(it).base());
                streaming_active_ = std::any_of(
                    messages_.begin(), messages_.end(),
                    [](const ChatWidgetMessage& m) { return m.is_streaming; });
                return true;
            }
        }
        return false;
    }

    void clear() {
        messages_.clear();
        streaming_active_ = false;
        content_lines_    = 0;
        scroll_pos_       = 0;
        auto_scroll_      = true;
        if (win_) {
            werase(win_);
            refresh();
        }
    }

    void scroll_up(int lines) {
        scroll_pos_ = std::max(0, scroll_pos_ - std::max(1, lines));
        auto_scroll_ = false;
    }

    void scroll_down(int lines) {
        const int max_s = max_scroll();
        scroll_pos_ = std::min(max_s, scroll_pos_ + std::max(1, lines));
        if (scroll_pos_ >= max_s) auto_scroll_ = true;
    }

    void scroll_to_top() {
        scroll_pos_  = 0;
        auto_scroll_ = false;
    }

    void scroll_to_bottom() {
        scroll_pos_  = max_scroll();
        auto_scroll_ = true;
    }

    size_t message_count() const { return messages_.size(); }
    const std::vector<ChatWidgetMessage>& messages() const { return messages_; }
    bool has_streaming() const { return streaming_active_; }

    std::string name() const override { return name_; }
    WidgetState state() const override { return state_; }
    bool is_interactive() const override { return false; }

private:
    void render_chat() {
        if (!win_ || !rect_.valid()) return;
        if (name_ == "tier2" || name_ == "tier3") {
            render_context_panel();
            return;
        }
        werase(win_);
        wmove(win_, 0, 0);

        int content_width = rect_.width - layout::PAD_CONTENT_MARGIN;
        if (content_width < layout::MIN_CONTENT_WIDTH) {
            content_width = std::max(1, rect_.width);
        }

        int line_y = 0;
        const int max_pad_lines = pad::INITIAL_LINES - 2;

        for (const auto& msg : messages_) {
            if (line_y >= max_pad_lines) break;
            render_message(msg, content_width, line_y, max_pad_lines);
        }

        content_lines_ = line_y;
        if (auto_scroll_) {
            scroll_pos_ = max_scroll();
        } else {
            scroll_pos_ = std::min(scroll_pos_, max_scroll());
        }

        refresh();
    }

    void render_context_panel() {
        if (rect_.width < 3 || rect_.height < 3) return;
        werase(win_);
        box(win_, 0, 0);
        const std::string label = !panel_title_.empty() ? panel_title_
            : (name_ == "tier2" ? "Tier 2" : "Tier 3");
        const std::string title = focused_ ? (" " + label + " * ") : (" " + label + " ");
        mvwaddstr(win_, 0, 2, title.c_str());

        const int body_width = std::max(1, rect_.width - 2);
        struct Row { std::string text; int color; int attr; };
        std::vector<Row> rows;
        for (const auto& msg : messages_) {
            std::string label;
            int pair = color::SYSTEM;
            int attr = A_DIM;
            if (msg.role == "system_prompt") { label = "[SYSTEM PROMPT] "; attr = A_BOLD; }
            else if (msg.role == "memory") { label = "[MEMORY] "; }
            else if (msg.role == "input") { label = "[INPUT] "; pair = color::USER; attr = A_BOLD; }
            else if (msg.role == "output") { label = "[OUTPUT] "; pair = color::ASSISTANT; attr = A_BOLD; }
            else { label = "[" + msg.role + "] "; }

            const int label_width = text::utf8_display_width(label);
            const auto wrapped = text::wrap_text(msg.content, std::max(1, body_width - label_width));
            if (wrapped.empty()) rows.push_back({label, pair, attr});
            else {
                rows.push_back({label + wrapped.front(), pair, attr});
                for (size_t i = 1; i < wrapped.size(); ++i)
                    rows.push_back({std::string(static_cast<size_t>(label_width), ' ') + wrapped[i], pair, attr});
            }
        }

        content_lines_ = static_cast<int>(rows.size());
        const int viewport = rect_.height - 2;
        const int max_s = std::max(0, content_lines_ - viewport);
        if (auto_scroll_) scroll_pos_ = max_s;
        else scroll_pos_ = std::min(scroll_pos_, max_s);
        for (int i = 0; i < viewport && scroll_pos_ + i < content_lines_; ++i) {
            const auto& row = rows[static_cast<size_t>(scroll_pos_ + i)];
            if (has_colors()) wattron(win_, COLOR_PAIR(row.color) | row.attr);
            mvwaddnstr(win_, i + 1, 1, row.text.c_str(), body_width);
            if (has_colors()) wattroff(win_, COLOR_PAIR(row.color) | row.attr);
        }
        wrefresh(win_);
    }

    void render_message(const ChatWidgetMessage& msg, int width, int& line_y, int max_y) {
        std::string prefix;
        int default_color = color::SYSTEM;
        int default_attr  = A_BOLD;

        if (msg.role == "user") {
            prefix        = "Anda: ";
            default_color = color::USER;
        } else if (msg.role == "assistant") {
            prefix        = "Asisten: ";
            default_color = color::ASSISTANT;
        } else if (msg.role == "system") {
            prefix        = "⚙ ";
            default_color = color::SYSTEM;
            default_attr  = A_DIM;
        } else if (msg.role == "error") {
            prefix        = "⚠ ";
            default_color = color::ERROR;
            default_attr  = A_BOLD;
        } else if (msg.role == "thinking") {
            prefix        = "[think] ";
            default_color = color::SYSTEM;
            default_attr  = A_DIM;
        } else if (msg.role == "system_prompt") {
            prefix = "[SYSTEM PROMPT] ";
            default_color = color::SYSTEM;
            default_attr = A_BOLD;
        } else if (msg.role == "memory") {
            prefix = "[MEMORY] ";
            default_color = color::SYSTEM;
            default_attr = A_DIM;
        } else if (msg.role == "input") {
            prefix = "[INPUT] ";
            default_color = color::USER;
            default_attr = A_BOLD;
        } else if (msg.role == "output") {
            prefix = "[OUTPUT] ";
            default_color = color::ASSISTANT;
            default_attr = A_BOLD;
        } else if (msg.role == "rag" || msg.role == "tool") {
            prefix        = "[" + msg.role + "] ";
            default_color = color::SYSTEM;
            default_attr  = A_DIM;
        } else {
            prefix        = msg.role + ": ";
            default_color = color::SYSTEM;
            default_attr  = A_NORMAL;
        }

        const int final_color = (msg.color_pair > 0) ? msg.color_pair : default_color;
        int final_attr        = (msg.attr != 0) ? msg.attr : default_attr;
        if (msg.is_streaming) final_attr |= A_BOLD;

        const int prefix_w = text::utf8_display_width(prefix);
        const int body_w   = std::max(1, width - prefix_w);

        // Opsional: tampilkan blok reasoning redup jika show_thinking_ aktif
        if (show_thinking_ && !msg.reasoning.empty() && line_y < max_y) {
            auto r_lines = text::wrap_text(msg.reasoning, std::max(1, width - 2));
            wattron(win_, COLOR_PAIR(color::SYSTEM) | A_DIM);
            for (size_t i = 0; i < r_lines.size() && line_y < max_y; ++i) {
                std::string p = (i == 0) ? "💭 " : "   ";
                mvwaddstr(win_, line_y++, 0, (p + r_lines[i]).c_str());
            }
            wattroff(win_, COLOR_PAIR(color::SYSTEM) | A_DIM);
        }

        if (line_y >= max_y) return;

        auto lines = text::wrap_text(msg.content, body_w);
        if (lines.empty()) lines.emplace_back("");

        for (size_t i = 0; i < lines.size() && line_y < max_y; ++i) {
            wmove(win_, line_y, 0);
            if (i == 0) {
                if (final_color > 0 && has_colors()) wattron(win_, COLOR_PAIR(final_color) | final_attr);
                waddstr(win_, prefix.c_str());
                if (final_color > 0 && has_colors()) wattroff(win_, COLOR_PAIR(final_color) | final_attr);
            } else if (prefix_w > 0) {
                waddstr(win_, std::string(static_cast<size_t>(prefix_w), ' ').c_str());
            }

            if (msg.role == "system" || msg.role == "rag" || msg.role == "memory" ||
                msg.role == "tool" || msg.role == "thinking") {
                wattron(win_, A_DIM);
                waddstr(win_, lines[i].c_str());
                wattroff(win_, A_DIM);
            } else {
                waddstr(win_, lines[i].c_str());
            }

            if (msg.is_streaming && i + 1 == lines.size()) {
                render_streaming_indicator();
            }
            ++line_y;
        }
    }

    void render_streaming_indicator() {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - streaming_start_).count();
        if ((elapsed / 500) % 2 == 0) {
            wattron(win_, A_REVERSE);
            waddstr(win_, " ");
            wattroff(win_, A_REVERSE);
        }
    }

    int max_scroll() const {
        if (!rect_.valid()) return 0;
        const int viewport = (name_ == "tier2" || name_ == "tier3")
            ? std::max(1, rect_.height - 2) : rect_.height;
        const int max_s = content_lines_ - viewport;
        return max_s > 0 ? max_s : 0;
    }

    std::string                    name_;
    std::string                    panel_title_;
    std::vector<ChatWidgetMessage> messages_;
    int                            content_lines_    = 0;
    int                            scroll_pos_       = 0;
    bool                           auto_scroll_      = true;
    bool                           streaming_active_ = false;
    bool                           show_thinking_    = false;
    bool                           focused_          = false;
    std::chrono::steady_clock::time_point streaming_start_;
};

} // namespace simulacrum::ui
