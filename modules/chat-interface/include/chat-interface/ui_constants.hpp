#pragma once

namespace simulacrum::ui {

namespace layout {
    constexpr int STATS_HEIGHT       = 3;  // log + model + metrics
    constexpr int INPUT_HEIGHT       = 1;
    constexpr int MIN_CHAT_HEIGHT    = 3;
    constexpr int PAD_CONTENT_MARGIN = 2;
    constexpr int MIN_CONTENT_WIDTH  = 10;
} // namespace layout

namespace pad {
    constexpr int INITIAL_LINES          = 5000;
    constexpr int MESSAGE_TRIM_THRESHOLD = 10;
} // namespace pad

namespace color {
    constexpr int USER      = 1;
    constexpr int ASSISTANT = 2;
    constexpr int ERROR     = 3;
    constexpr int SYSTEM    = 4;
} // namespace color

namespace timing {
    constexpr int INPUT_POLL_INTERVAL_MS = 30;
    constexpr int AUTO_EXIT_DELAY_MS     = 500;
} // namespace timing

namespace key {
    constexpr int CTRL_C        = 3;
    constexpr int CTRL_D        = 4;
    constexpr int BACKSPACE_ALT = 8;
    constexpr int ESC           = 27;
    constexpr int BACKSPACE     = 127;
} // namespace key

} // namespace simulacrum::ui
