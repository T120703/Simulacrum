#pragma once
#include <cstdio>
#include <stdexcept>
#include <string>

struct _win_st;
typedef struct _win_st WINDOW;
struct screen;
typedef struct screen SCREEN;

namespace simulacrum::ui {

// RAII guard untuk ncurses: initscr/newterm + endwin + cleanup.
// Menggunakan /dev/tty langsung agar output tidak terpengaruh LogCapture.
class NcursesGuard {
public:
    NcursesGuard() { initialize(); }
    ~NcursesGuard() { cleanup(); }

    NcursesGuard(const NcursesGuard&) = delete;
    NcursesGuard& operator=(const NcursesGuard&) = delete;

    bool has_colors_enabled() const { return has_colors_; }
    SCREEN* screen() const { return screen_; }
    FILE*   tty_in()  const { return tty_in_; }
    FILE*   tty_out() const { return tty_out_; }

private:
    void initialize();
    void cleanup();

    SCREEN* screen_   = nullptr;
    FILE*   tty_in_   = nullptr;
    FILE*   tty_out_  = nullptr;
    bool    has_colors_ = false;
    bool    initialized_ = false;
};

} // namespace simulacrum::ui