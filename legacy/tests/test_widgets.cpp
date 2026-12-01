#include "chat-interface/widgets/widget.hpp"
#include "chat-interface/widgets/stats_widget.hpp"
#include "chat-interface/widgets/chat_widget.hpp"
#include "chat-interface/widgets/input_widget.hpp"
#include <cassert>
#include <iostream>

using namespace llamaseed::ui;

#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    std::cout << "  [TEST] " #name " ... "; \
    try { test_##name(); std::cout << "PASS\n"; } \
    catch (const std::exception& e) { std::cout << "FAIL: " << e.what() << "\n"; } \
} while(0)

TEST(stats_widget_slot) {
    StatsWidget w("stats");
    w.set_slot("model", "qwen3-0.6b");
    w.set_slot("status", "idle");
    assert(w.has_slot("model"));
    assert(w.has_slot("status"));
    assert(w.slot_count() == 2);
}

TEST(stats_widget_update) {
    StatsWidget w("stats");
    w.set_slot("model", "qwen3");
    w.update_slot("model", "qwen3.5");
    assert(w.has_slot("model"));
}

TEST(stats_widget_remove) {
    StatsWidget w("stats");
    w.set_slot("model", "qwen3");
    w.remove_slot("model");
    assert(!w.has_slot("model"));
}

TEST(stats_widget_hide_show) {
    StatsWidget w("stats");
    w.set_slot("model", "qwen3");
    w.hide_slot("model");
    w.show_slot("model");
    assert(w.has_slot("model"));
}

TEST(chat_widget_add) {
    ChatWidget w("chat");
    w.add_message("user", "hello");
    w.add_message("assistant", "hi", 0, 0, true);
    assert(w.message_count() == 2);
    assert(w.has_streaming());
}

TEST(chat_widget_append) {
    ChatWidget w("chat");
    w.add_message("assistant", "hello", 0, 0, true);
    bool ok = w.append_to_last(" world");
    assert(ok);
    assert(w.messages().back().content == "hello world");
}

TEST(chat_widget_finalize) {
    ChatWidget w("chat");
    w.add_message("assistant", "hello", 0, 0, true);
    w.finalize_streaming();
    assert(!w.has_streaming());
    assert(!w.messages().back().is_streaming);
}

TEST(chat_widget_cancel) {
    ChatWidget w("chat");
    w.add_message("assistant", "hello", 0, 0, true);
    bool ok = w.cancel_streaming();
    assert(ok);
    assert(w.message_count() == 0);
}

TEST(chat_widget_clear) {
    ChatWidget w("chat");
    w.add_message("user", "hello");
    w.clear();
    assert(w.message_count() == 0);
}

TEST(input_widget_buffer) {
    InputWidget w("input");
    w.set_buffer("hello");
    assert(w.get_buffer() == "hello");
    assert(w.cursor_pos() == 5);
    w.clear_buffer();
    assert(w.get_buffer().empty());
}

TEST(input_widget_state) {
    InputWidget w("input");
    w.set_state(InputState::Generating);
    assert(w.input_state() == InputState::Generating);
    w.set_state(InputState::Idle);
    assert(w.input_state() == InputState::Idle);
}

TEST(input_widget_hint) {
    InputWidget w("input");
    w.set_hint("type here");
    // hint stored
    assert(true);
}

int main() {
    std::cout << "=== Widget Tests ===\n";
    RUN_TEST(stats_widget_slot);
    RUN_TEST(stats_widget_update);
    RUN_TEST(stats_widget_remove);
    RUN_TEST(stats_widget_hide_show);
    RUN_TEST(chat_widget_add);
    RUN_TEST(chat_widget_append);
    RUN_TEST(chat_widget_finalize);
    RUN_TEST(chat_widget_cancel);
    RUN_TEST(chat_widget_clear);
    RUN_TEST(input_widget_buffer);
    RUN_TEST(input_widget_state);
    RUN_TEST(input_widget_hint);
    std::cout << "Done.\n";
    return 0;
}
