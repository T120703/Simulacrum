#pragma once
#include "chat-interface/text_utils.hpp"
#include "chat-interface/ui_constants.hpp"
#include "chat-interface/widgets/widget.hpp"
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace simulacrum::ui {

struct StatsSlot {
    std::string                  id;
    std::string                  content;
    int                          color_pair   = 0;
    int                          attr         = 0;
    int                          order        = 0;
    bool                         visible      = true;
    bool                         is_streaming = false;
    std::function<std::string()> stream_fn;
};

class StatsWidget : public Widget {
public:
    explicit StatsWidget(std::string name = "stats")
        : name_(std::move(name)) {}

    void mount(WINDOW* win, const WindowRect& rect) override {
        win_  = win;
        rect_ = rect;
    }

    void unmount() override { win_ = nullptr; }

    void resize(const WindowRect& new_rect) override {
        rect_ = new_rect;
    }

    void render() override {
        if (!win_ || !visible_) return;
        render_slots();
    }

    void refresh() override {
        if (win_) wrefresh(win_);
    }

    void set_slot(const std::string& id,
                  const std::string& content,
                  int color_pair = 0,
                  int attr = 0,
                  int order = -1) {
        for (auto& slot : slots_) {
            if (slot.id == id) {
                slot.content      = content;
                slot.color_pair   = color_pair;
                slot.attr         = attr;
                slot.is_streaming = false;
                slot.stream_fn    = nullptr;
                if (order >= 0) slot.order = order;
                sort_slots();
                return;
            }
        }

        StatsSlot slot;
        slot.id         = id;
        slot.content    = content;
        slot.color_pair = color_pair;
        slot.attr       = attr;
        slot.order      = (order >= 0) ? order : static_cast<int>(slots_.size());
        slots_.push_back(std::move(slot));
        sort_slots();
    }

    void update_slot(const std::string& id, const std::string& content) {
        for (auto& slot : slots_) {
            if (slot.id == id) {
                slot.content = content;
                return;
            }
        }
    }

    void set_streaming_slot(const std::string& id,
                            std::function<std::string()> fn,
                            int color_pair = 0,
                            int attr = 0,
                            int order = -1) {
        for (auto& slot : slots_) {
            if (slot.id == id) {
                slot.content      = fn ? fn() : "";
                slot.color_pair   = color_pair;
                slot.attr         = attr;
                slot.is_streaming = true;
                slot.stream_fn    = std::move(fn);
                if (order >= 0) slot.order = order;
                sort_slots();
                return;
            }
        }

        StatsSlot slot;
        slot.id           = id;
        slot.content      = fn ? fn() : "";
        slot.color_pair   = color_pair;
        slot.attr         = attr;
        slot.order        = (order >= 0) ? order : static_cast<int>(slots_.size());
        slot.is_streaming = true;
        slot.stream_fn    = std::move(fn);
        slots_.push_back(std::move(slot));
        sort_slots();
    }

    void remove_slot(const std::string& id) {
        slots_.erase(
            std::remove_if(slots_.begin(), slots_.end(),
                [&id](const StatsSlot& s) { return s.id == id; }),
            slots_.end());
    }

    void hide_slot(const std::string& id) {
        for (auto& slot : slots_) {
            if (slot.id == id) { slot.visible = false; return; }
        }
    }

    void show_slot(const std::string& id) {
        for (auto& slot : slots_) {
            if (slot.id == id) { slot.visible = true; return; }
        }
    }

    void clear() {
        slots_.clear();
        if (win_) {
            werase(win_);
            wrefresh(win_);
        }
    }

    size_t slot_count() const { return slots_.size(); }
    bool has_slot(const std::string& id) const {
        return std::any_of(slots_.begin(), slots_.end(),
                           [&id](const StatsSlot& s) { return s.id == id; });
    }

    bool has_streaming_slots() const {
        return std::any_of(slots_.begin(), slots_.end(),
                           [](const StatsSlot& s) { return s.visible && s.is_streaming && s.stream_fn; });
    }

    std::string name() const override { return name_; }
    WidgetState state() const override { return state_; }
    bool is_interactive() const override { return false; }

private:
    void sort_slots() {
        std::sort(slots_.begin(), slots_.end(),
            [](const StatsSlot& a, const StatsSlot& b) {
                return a.order < b.order;
            });
    }

    void render_slots() {
        if (!win_ || !rect_.valid()) return;
        werase(win_);

        int y = 0;
        for (const auto& slot : slots_) {
            if (!slot.visible) continue;
            if (y >= rect_.height) break;
            render_slot(slot, y++);
        }

        wrefresh(win_);
    }

    void render_slot(const StatsSlot& slot, int y) {
        std::string prefix;
        int default_color = color::SYSTEM;
        int default_attr  = A_NORMAL;

        if (slot.id == "model") {
            prefix        = "🌱 ";
            default_color = color::USER;
            default_attr  = A_BOLD;
        } else if (slot.id == "status") {
            prefix        = "";
            default_color = color::ASSISTANT;
            default_attr  = A_BOLD;
        } else if (slot.id == "metrics") {
            prefix        = "";
            default_color = color::SYSTEM;
            default_attr  = A_DIM;
        } else if (slot.id == "log") {
            prefix        = slot.content.empty() ? "" : "⚙ ";
            default_color = color::SYSTEM;
            default_attr  = A_DIM;
        } else if (slot.id == "cognitive") {
            prefix        = "🧠 ";
            default_color = color::SYSTEM;
            default_attr  = A_DIM;
        } else {
            prefix        = slot.id + ": ";
            default_color = color::SYSTEM;
            default_attr  = A_NORMAL;
        }

        const int final_color = (slot.color_pair > 0) ? slot.color_pair : default_color;
        const int final_attr  = (slot.attr != 0) ? slot.attr : default_attr;

        const std::string raw = (slot.is_streaming && slot.stream_fn)
            ? slot.stream_fn()
            : slot.content;
        const std::string line = text::utf8_truncate_to_width(prefix + raw, rect_.width);

        if (final_color > 0 && has_colors()) {
            wattron(win_, COLOR_PAIR(final_color) | final_attr);
        }
        mvwaddstr(win_, y, 0, line.c_str());
        if (final_color > 0 && has_colors()) {
            wattroff(win_, COLOR_PAIR(final_color) | final_attr);
        }
    }

    std::string            name_;
    std::vector<StatsSlot> slots_;
};

} // namespace simulacrum::ui