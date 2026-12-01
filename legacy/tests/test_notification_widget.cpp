// tests/test_notification_widget.cpp
// Unit tests for NotificationWidget (pure logic, no ncurses)
#include "chat-interface/widgets/notification_widget.hpp"
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>

using namespace llamaseed::ui;

#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    std::cout << "  [TEST] " #name " ... "; \
    try { test_##name(); std::cout << "PASS\n"; } \
    catch (const std::exception& e) { std::cout << "FAIL: " << e.what() << "\n"; } \
} while(0)

// Helper: buat widget tanpa mount (untuk test logic saja)
std::shared_ptr<NotificationWidget> make_widget(size_t max_visible = 3, int default_dur = 5000) {
    auto w = std::make_shared<NotificationWidget>("test", max_visible, default_dur);
    w->set_auto_render(false);  // Disable auto-render untuk test
    return w;
}

TEST(create_empty) {
    auto w = make_widget();
    assert(w->active_count() == 0);
    assert(!w->has_notifications());
    assert(w->name() == "test");
    assert(!w->is_interactive());
}

TEST(notify_info) {
    auto w = make_widget();
    w->info("Hello", 5000);
    assert(w->active_count() == 1);
    assert(w->has_notifications());
    assert(w->notifications()[0].message == "Hello");
    assert(w->notifications()[0].priority == NotificationPriority::Info);
}

TEST(notify_warning) {
    auto w = make_widget();
    w->warning("Careful", 3000);
    assert(w->active_count() == 1);
    assert(w->notifications()[0].priority == NotificationPriority::Warning);
}

TEST(notify_error_permanent) {
    auto w = make_widget();
    w->error("Critical", 0);  // 0 = permanent
    assert(w->active_count() == 1);
    assert(w->notifications()[0].duration_ms == 0);
    assert(!w->notifications()[0].is_expired());  // Permanent tidak expired
}

TEST(notify_success) {
    auto w = make_widget();
    w->success("Done", 2000);
    assert(w->active_count() == 1);
    assert(w->notifications()[0].priority == NotificationPriority::Success);
}

TEST(default_duration) {
    auto w = make_widget(3, 7000);  // default 7 detik
    w->info("Test");  // pakai default
    assert(w->notifications()[0].duration_ms == 7000);
}

TEST(explicit_duration_override) {
    auto w = make_widget(3, 5000);
    w->info("Test", 3000);  // override
    assert(w->notifications()[0].duration_ms == 3000);
}

TEST(permanent_duration) {
    auto w = make_widget();
    w->info("Permanent", 0);
    assert(w->notifications()[0].duration_ms == 0);
    assert(!w->notifications()[0].is_expired());
}

TEST(timer_expires) {
    auto w = make_widget();
    w->info("Short", 100);  // 100ms
    assert(w->active_count() == 1);

    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    // is_expired() harus true
    assert(w->notifications()[0].is_expired());
}

TEST(dismiss_by_index) {
    auto w = make_widget();
    w->info("A", 5000);
    w->info("B", 5000);
    w->info("C", 5000);
    assert(w->active_count() == 3);

    w->dismiss(1);  // dismiss "B"
    assert(w->active_count() == 2);
    assert(w->notifications()[0].message == "A");
    assert(w->notifications()[1].message == "C");
}

TEST(dismiss_all) {
    auto w = make_widget();
    w->info("A", 5000);
    w->info("B", 5000);
    w->info("C", 5000);
    assert(w->active_count() == 3);

    w->dismiss_all();
    assert(w->active_count() == 0);
}

TEST(clear) {
    auto w = make_widget();
    w->info("A", 5000);
    w->info("B", 5000);
    assert(w->active_count() == 2);

    w->clear();
    assert(w->active_count() == 0);
}

TEST(max_visible_stack) {
    auto w = make_widget(2, 5000);  // max 2 visible
    w->info("A", 5000);
    w->info("B", 5000);
    w->info("C", 5000);
    w->info("D", 5000);
    assert(w->active_count() == 4);  // Semua ada di vector
    // Tapi saat render, hanya 2 terakhir yang tampil
    // (Logic render di test terpisah dengan ncurses)
}

TEST(remaining_ms) {
    auto w = make_widget();
    w->info("Test", 1000);
    auto& n = w->notifications()[0];

    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    int remaining = n.remaining_ms();
    assert(remaining > 700 && remaining <= 1000);
}

TEST(permanent_remaining_ms) {
    auto w = make_widget();
    w->info("Permanent", 0);
    assert(w->notifications()[0].remaining_ms() == -1);
}

TEST(multiple_priorities) {
    auto w = make_widget();
    w->info("Info", 5000);
    w->warning("Warning", 5000);
    w->error("Error", 0);
    w->success("Success", 5000);

    assert(w->active_count() == 4);
    assert(w->notifications()[0].priority == NotificationPriority::Info);
    assert(w->notifications()[1].priority == NotificationPriority::Warning);
    assert(w->notifications()[2].priority == NotificationPriority::Error);
    assert(w->notifications()[3].priority == NotificationPriority::Success);
}

TEST(set_max_visible) {
    auto w = make_widget(3, 5000);
    assert(w->max_visible() == 3);
    w->set_max_visible(5);
    assert(w->max_visible() == 5);
}

TEST(set_default_duration) {
    auto w = make_widget(3, 5000);
    assert(w->default_duration() == 5000);
    w->set_default_duration(8000);
    assert(w->default_duration() == 8000);
}

int main() {
    std::cout << "=== Notification Widget Tests ===\n";
    RUN_TEST(create_empty);
    RUN_TEST(notify_info);
    RUN_TEST(notify_warning);
    RUN_TEST(notify_error_permanent);
    RUN_TEST(notify_success);
    RUN_TEST(default_duration);
    RUN_TEST(explicit_duration_override);
    RUN_TEST(permanent_duration);
    RUN_TEST(timer_expires);
    RUN_TEST(dismiss_by_index);
    RUN_TEST(dismiss_all);
    RUN_TEST(clear);
    RUN_TEST(max_visible_stack);
    RUN_TEST(remaining_ms);
    RUN_TEST(permanent_remaining_ms);
    RUN_TEST(multiple_priorities);
    RUN_TEST(set_max_visible);
    RUN_TEST(set_default_duration);
    std::cout << "=== Done ===\n";
    return 0;
}