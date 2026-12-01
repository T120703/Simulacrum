#include "chat-interface/ncurses_guard.hpp"
#include "chat-interface/ui_constants.hpp"
#include <locale.h>
#include <ncurses.h>

namespace simulacrum::ui {

void NcursesGuard::initialize() {
    setlocale(LC_ALL, "");
    // Pertahankan pemisah desimal titik untuk parser numerik di modul lain
    setlocale(LC_NUMERIC, "C");

    tty_out_ = fopen("/dev/tty", "w");
    tty_in_  = fopen("/dev/tty", "r");

    if (tty_out_ && tty_in_) {
        screen_ = newterm(nullptr, tty_out_, tty_in_);
        if (!screen_) {
            fclose(tty_out_); tty_out_ = nullptr;
            fclose(tty_in_);  tty_in_  = nullptr;
            initscr();
        } else {
            set_term(screen_);
        }
    } else {
        initscr();
    }

    noecho();
    cbreak();
    curs_set(1);

    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(color::USER,      COLOR_BLUE,   -1);
        init_pair(color::ASSISTANT, COLOR_GREEN,  -1);
        init_pair(color::ERROR,     COLOR_RED,    -1);
        init_pair(color::SYSTEM,    COLOR_YELLOW, -1);
        has_colors_ = true;
    }
    initialized_ = true;
}

void NcursesGuard::cleanup() {
    if (!initialized_) return;
    endwin();
    if (screen_) {
        delscreen(screen_);
        screen_ = nullptr;
    }
    if (tty_out_) { fclose(tty_out_); tty_out_ = nullptr; }
    if (tty_in_)  { fclose(tty_in_);  tty_in_  = nullptr; }
    initialized_ = false;
}

} // namespace simulacrum::ui
