// modules/chat-interface/include/chat-interface/window_manager.hpp
#pragma once

#include "chat-interface/layout_node.hpp"
#include "chat-interface/layout_presets.hpp"
#include "chat-interface/ui_constants.hpp"
#include <memory>
#include <string>
#include <unordered_map>

struct _win_st;
typedef struct _win_st WINDOW;

namespace simulacrum::ui {

// =========================================================================
// WINDOW MANAGER — Sinkronisasi layout tree ↔ ncurses WINDOW*
// =========================================================================
class WindowManager {
public:
    // Constructor: terima layout tree (default: classic)
    explicit WindowManager(std::shared_ptr<LayoutNode> root = nullptr);
    ~WindowManager();

    WindowManager(const WindowManager&) = delete;
    WindowManager& operator=(const WindowManager&) = delete;

    // =====================================================================
    // LIFECYCLE
    // =====================================================================
    void create_all();
    void destroy_all();
    void handle_resize();

    // =====================================================================
    // LAYOUT MANAGEMENT
    // =====================================================================
    void set_layout(std::shared_ptr<LayoutNode> root);
    const LayoutNode& layout() const { return *root_; }
    LayoutNode&       layout()       { return *root_; }

    // =====================================================================
    // WINDOW QUERY (by name)
    // =====================================================================
    WINDOW* get_window(const std::string& name) const;
    WindowRect get_rect(const std::string& name) const;

    // =====================================================================
    // BACKWARD-COMPATIBLE ACCESSORS
    // =====================================================================
    WINDOW* chat_pad()  const { return get_window("chat"); }
    WINDOW* stats_win() const { return get_window("stats"); }
    WINDOW* input_win() const { return get_window("input"); }

    int chat_height()   const;
    int content_width() const;
    int rows() const;
    int cols() const;

    void ensure_input_window();

private:
    std::shared_ptr<LayoutNode> root_;
    std::unordered_map<std::string, WINDOW*> windows_;
    std::unordered_map<std::string, WindowRect> cached_rects_;

    void recompute_layout();
    void sync_windows();
    WINDOW* create_window_for_leaf(LayoutNode* leaf);
};

} // namespace simulacrum::ui