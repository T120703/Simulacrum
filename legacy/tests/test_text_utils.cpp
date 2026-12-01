// tests/test_text_utils.cpp
// Unit tests for chat-interface text utilities

#include "chat-interface/text_utils.hpp"
#include "chat-interface/ui_constants.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace llamaseed::ui::text;

#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    std::cout << "  [TEST] " #name " ... "; \
    try { test_##name(); std::cout << "PASS\n"; } \
    catch (const std::exception& e) { std::cout << "FAIL: " << e.what() << "\n"; } \
} while(0)

TEST(strip_ansi_basic) {
    assert(strip_ansi("\033[31mred\033[0m") == "red");
    assert(strip_ansi("plain") == "plain");
    assert(strip_ansi("\033[1;32mbold green\033[0m") == "bold green");
}

TEST(strip_ansi_empty) {
    assert(strip_ansi("") == "");
}

TEST(wrap_text_basic) {
    auto lines = wrap_text("hello world", 5);
    assert(lines.size() == 2);
    assert(lines[0] == "hello");
    assert(lines[1] == "world");
}

TEST(wrap_text_single_word) {
    auto lines = wrap_text("hello", 10);
    assert(lines.size() == 1);
    assert(lines[0] == "hello");
}

TEST(wrap_text_empty) {
    auto lines = wrap_text("", 10);
    assert(lines.empty() || lines.size() == 1);
}

TEST(wrap_text_long_word) {
    auto lines = wrap_text("superlongword", 5);
    assert(lines.size() >= 1);
}

int main() {
    std::cout << "=== Text Utils Tests ===\n";
    RUN_TEST(strip_ansi_basic);
    RUN_TEST(strip_ansi_empty);
    RUN_TEST(wrap_text_basic);
    RUN_TEST(wrap_text_single_word);
    RUN_TEST(wrap_text_empty);
    RUN_TEST(wrap_text_long_word);
    std::cout << "=== Done ===\n";
    return 0;
}