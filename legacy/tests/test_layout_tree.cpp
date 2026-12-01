// tests/test_layout_tree.cpp
#include "chat-interface/layout_node.hpp"
#include "chat-interface/layout_presets.hpp"
#include <cassert>
#include <iostream>

using namespace llamaseed::ui;

#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    std::cout << "  [TEST] " #name " ... "; \
    try { test_##name(); std::cout << "PASS\n"; } \
    catch (const std::exception& e) { std::cout << "FAIL: " << e.what() << "\n"; } \
} while(0)

// =========================================================================
// TEST CASES
// =========================================================================
TEST(vbox_basic) {
    auto root = make_vbox();
    root->add_leaf("a", RegionSpec::fixed(2));
    root->add_leaf("b", RegionSpec::flex());
    root->add_leaf("c", RegionSpec::fixed(3));

    root->layout({0, 0, 10, 80});

    assert(root->find("a")->rect().height == 2);
    assert(root->find("b")->rect().height == 5);
    assert(root->find("c")->rect().height == 3);

    assert(root->find("a")->rect().y == 0);
    assert(root->find("b")->rect().y == 2);
    assert(root->find("c")->rect().y == 7);
}

TEST(hbox_basic) {
    auto root = make_hbox();
    root->add_leaf("a", RegionSpec::fixed(20));
    root->add_leaf("b", RegionSpec::flex());
    root->add_leaf("c", RegionSpec::ratio(0.25f));

    root->layout({0, 0, 10, 100});

    assert(root->find("a")->rect().width == 20);
    assert(root->find("c")->rect().width == 20);
    assert(root->find("b")->rect().width == 60);

    assert(root->find("a")->rect().x == 0);
    assert(root->find("b")->rect().x == 20);
    assert(root->find("c")->rect().x == 80);
}

TEST(nested_layout) {
    auto root = make_vbox();
    root->add_leaf("header", RegionSpec::fixed(2));

    auto middle = make_hbox();
    middle->add_leaf("left",  RegionSpec::ratio(0.3f));
    middle->add_leaf("right", RegionSpec::ratio(0.7f));
    root->add(middle);

    root->add_leaf("footer", RegionSpec::fixed(1));

    root->layout({0, 0, 20, 100});

    assert(root->find("header")->rect().height == 2);
    assert(root->find("footer")->rect().height == 1);

    auto* left = root->find("left");
    assert(left != nullptr);
    assert(left->rect().y == 2);
    assert(left->rect().height == 17);
    assert(left->rect().width == 30);

    auto* right = root->find("right");
    assert(right->rect().x == 30);
    assert(right->rect().width == 70);
}

TEST(flex_weights) {
    auto root = make_vbox();
    root->add_leaf("a", RegionSpec::flex(1.0f));
    root->add_leaf("b", RegionSpec::flex(2.0f));
    root->add_leaf("c", RegionSpec::flex(1.0f));

    root->layout({0, 0, 12, 80});

    assert(root->find("a")->rect().height == 3);
    assert(root->find("b")->rect().height == 6);
    assert(root->find("c")->rect().height == 3);
}

TEST(min_max_constraints) {
    auto root = make_vbox();
    root->add_leaf("a", RegionSpec::ratio(0.5f, 3, 5));
    root->add_leaf("b", RegionSpec::flex());

    root->layout({0, 0, 4, 80});
    assert(root->find("a")->rect().height == 3);
    assert(root->find("b")->rect().height == 1);

    root->layout({0, 0, 20, 80});
    assert(root->find("a")->rect().height == 5);
    assert(root->find("b")->rect().height == 15);
}

TEST(spacing) {
    auto root = make_vbox();
    root->set_spacing(1);
    root->add_leaf("a", RegionSpec::fixed(2));
    root->add_leaf("b", RegionSpec::fixed(2));
    root->add_leaf("c", RegionSpec::fixed(2));

    root->layout({0, 0, 10, 80});

    assert(root->find("a")->rect().y == 0);
    assert(root->find("b")->rect().y == 3);
    assert(root->find("c")->rect().y == 6);
}

TEST(padding_margin) {
    auto root = make_vbox();
    root->set_padding(1);
    root->set_margin(1);
    root->add_leaf("a", RegionSpec::flex());

    root->layout({0, 0, 10, 80});

    assert(root->find("a")->rect().y == 2);
    assert(root->find("a")->rect().height == 6);
    assert(root->find("a")->rect().x == 2);
    assert(root->find("a")->rect().width == 76);
}

TEST(find_and_leaves) {
    auto root = make_vbox();
    root->add_leaf("a", RegionSpec::fixed(1));
    auto nested = make_hbox();
    nested->add_leaf("b", RegionSpec::flex());
    nested->add_leaf("c", RegionSpec::flex());
    root->add(nested);

    assert(root->find("a") != nullptr);
    assert(root->find("b") != nullptr);
    assert(root->find("c") != nullptr);
    assert(root->find("d") == nullptr);

    auto leaves = root->leaves();
    assert(leaves.size() == 3);
}

TEST(preset_classic_24x80) {
    auto root = presets::classic_chat();
    root->layout({0, 0, 24, 80});

    assert(root->find("stats")->rect().height == 2);
    assert(root->find("chat")->rect().height == 19);  // 24-2-2-1
    assert(root->find("log")->rect().height == 2);
    assert(root->find("input")->rect().height == 1);

    assert(root->find("stats")->rect().y == 0);
    assert(root->find("chat")->rect().y == 2);
    assert(root->find("log")->rect().y == 21);
    assert(root->find("input")->rect().y == 23);
}

TEST(preset_compact) {
    auto root = presets::compact_chat();
    root->layout({0, 0, 20, 80});

    assert(root->find("stats")->rect().height == 1);
    assert(root->find("chat")->rect().height == 18);
    assert(root->find("input")->rect().height == 1);
}

TEST(preset_dashboard) {
    auto root = presets::dashboard_chat();
    root->layout({0, 0, 30, 100});

    // Header: stats (60%) + perf (40%)
    auto* stats = root->find("stats");
    auto* perf = root->find("perf");
    assert(stats != nullptr && perf != nullptr);
    assert(stats->rect().y == 0);
    assert(stats->rect().height == 2);
    assert(stats->rect().width == 60);
    assert(perf->rect().x == 60);
    assert(perf->rect().width == 40);

    // Chat: full width, flex
    auto* chat = root->find("chat");
    assert(chat != nullptr);
    assert(chat->rect().y == 2);
    assert(chat->rect().width == 100);

    // Footer: log (70%) + input (30%)
    auto* log = root->find("log");
    auto* input = root->find("input");
    assert(log != nullptr && input != nullptr);
    assert(log->rect().width == 70);
    assert(input->rect().x == 70);
    assert(input->rect().width == 30);
}

// =========================================================================
// MAIN
// =========================================================================
int main() {
    std::cout << "=== Layout Tree Tests ===\n";
    RUN_TEST(vbox_basic);
    RUN_TEST(hbox_basic);
    RUN_TEST(nested_layout);
    RUN_TEST(flex_weights);
    RUN_TEST(min_max_constraints);
    RUN_TEST(spacing);
    RUN_TEST(padding_margin);
    RUN_TEST(find_and_leaves);
    RUN_TEST(preset_classic_24x80);
    RUN_TEST(preset_compact);
    RUN_TEST(preset_dashboard);
    std::cout << "=== Done ===\n";
    return 0;
}