#pragma once
#include "chat-interface/region_spec.hpp"
#include <ncurses.h>
#include <memory>
#include <string>

namespace simulacrum::ui {

enum class WidgetState {
    Idle,
    Active,
    Focused,
    Disabled
};

class Widget {
public:
    using Ptr = std::shared_ptr<Widget>;
    virtual ~Widget() = default;

    virtual void mount(WINDOW* win, const WindowRect& rect) = 0;
    virtual void unmount() = 0;
    virtual void resize(const WindowRect& new_rect) = 0;
    virtual void render() = 0;
    virtual void refresh() = 0;
    virtual std::string name() const = 0;
    virtual WidgetState state() const = 0;
    virtual bool is_interactive() const = 0;

    void set_visible(bool v) { visible_ = v; }
    bool visible() const { return visible_; }
    bool is_mounted() const { return win_ != nullptr; }

protected:
    WINDOW*     win_ = nullptr;
    WindowRect  rect_;
    WidgetState state_ = WidgetState::Idle;
    bool        visible_ = true;
};

} // namespace simulacrum::ui
