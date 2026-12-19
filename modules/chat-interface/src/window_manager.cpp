// modules/chat-interface/src/window_manager.cpp
#include "chat-interface/window_manager.hpp"
#include "chat-interface/ui_constants.hpp"
#include <ncurses.h>

namespace simulacrum::ui {

WindowManager::WindowManager(std::shared_ptr<LayoutNode> root)
    : root_(std::move(root)) {
    if (!root_) {
        root_ = presets::classic_chat();
    }
}

WindowManager::~WindowManager() {
    destroy_all();
}

// =========================================================================
// LIFECYCLE
// =========================================================================
void WindowManager::create_all() {
    recompute_layout();
    sync_windows();
}

void WindowManager::destroy_all() {
    for (auto& [name, win] : windows_) {
        if (win) delwin(win);
    }
    windows_.clear();
    cached_rects_.clear();
}

// modules/chat-interface/src/window_manager.cpp
void WindowManager::handle_resize() {
    // Proper ncurses re-initialization
    endwin();
    refresh();  // Re-enter ncurses mode
    
    // Destroy old windows
    destroy_all();
    
    // Create new windows with updated dimensions
    create_all();
    
    // Final refresh
    refresh();
    
    // Force cursor visibility
    curs_set(1);
}

// =========================================================================
// LAYOUT MANAGEMENT
// =========================================================================
void WindowManager::set_layout(std::shared_ptr<LayoutNode> root) {
    if (!root) return;
    destroy_all();
    root_ = std::move(root);
    create_all();
}

void WindowManager::recompute_layout() {
    if (!root_) return;
    root_->layout({0, 0, LINES, COLS});
}

void WindowManager::sync_windows() {
    if (!root_) return;

    auto leaves = root_->leaves();
    for (auto* leaf : leaves) {
        const std::string& name = leaf->name();
        WindowRect new_rect = leaf->rect();

        auto it = windows_.find(name);
        if (it == windows_.end()) {
            // Window baru
            WINDOW* win = create_window_for_leaf(leaf);
            if (win) {
                windows_[name] = win;
                cached_rects_[name] = new_rect;
            }
        } else {
            // Window sudah ada — cek apakah rect berubah
            auto cached_it = cached_rects_.find(name);
            if (cached_it == cached_rects_.end() || cached_it->second != new_rect) {
                // Rect berubah → recreate window
                delwin(it->second);
                WINDOW* win = create_window_for_leaf(leaf);
                it->second = win;
                cached_rects_[name] = new_rect;
            }
        }
    }
}

WINDOW* WindowManager::create_window_for_leaf(LayoutNode* leaf) {
    if (!leaf) return nullptr;
    WindowRect rect = leaf->rect();
    if (!rect.valid()) return nullptr;

    WINDOW* win = nullptr;
    if (leaf->name() == "chat") {
        // Chat pakai pad (scrollable)
        win = newpad(pad::INITIAL_LINES, rect.width);
    } else {
        win = newwin(rect.height, rect.width, rect.y, rect.x);
    }

    if (!win) return nullptr;

    // Borders are drawn by the mounted ChatWidgets so they survive redraws.
    // Setup khusus per window
    if (leaf->name() == "input") {
        keypad(win, TRUE);
        nodelay(win, TRUE);
    }

    return win;
}

// =========================================================================
// WINDOW QUERY
// =========================================================================
WINDOW* WindowManager::get_window(const std::string& name) const {
    auto it = windows_.find(name);
    return it != windows_.end() ? it->second : nullptr;
}

WindowRect WindowManager::get_rect(const std::string& name) const {
    if (!root_) return {};
    auto* node = root_->find(name);
    return node ? node->rect() : WindowRect{};
}

// =========================================================================
// BACKWARD-COMPATIBLE ACCESSORS
// =========================================================================
int WindowManager::chat_height() const {
    auto rect = get_rect("chat");
    return rect.height > 0 ? rect.height : layout::MIN_CHAT_HEIGHT;
}

int WindowManager::content_width() const {
    auto rect = get_rect("chat");
    int w = rect.width - layout::PAD_CONTENT_MARGIN;
    if (w < layout::MIN_CONTENT_WIDTH) w = layout::MIN_CONTENT_WIDTH;
    return w;
}

int WindowManager::rows() const { return LINES; }
int WindowManager::cols() const { return COLS; }

void WindowManager::ensure_input_window() {
    WINDOW* win = get_window("input");
    if (win) {
        nodelay(win, TRUE);
        return;
    }
    // Fallback: recreate via layout
    auto* node = root_ ? root_->find("input") : nullptr;
    if (node) {
        WINDOW* new_win = create_window_for_leaf(const_cast<LayoutNode*>(node));
        if (new_win) {
            windows_["input"] = new_win;
            cached_rects_["input"] = node->rect();
        }
    }
}

} // namespace simulacrum::ui