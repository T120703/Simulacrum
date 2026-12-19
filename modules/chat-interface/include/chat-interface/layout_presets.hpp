#pragma once
#include "chat-interface/layout_node.hpp"
#include "chat-interface/ui_constants.hpp"
#include <algorithm>

namespace simulacrum::ui::presets {

// +------------------------------------------+
// | chat  (flex, ambil sisa)                 |
// +------------------------------------------+
// | stats (log + model + metrics)            |
// +------------------------------------------+
// | input (1 baris)                          |
// +------------------------------------------+
inline std::shared_ptr<LayoutNode> cognitive_chat(int stats_height = layout::STATS_HEIGHT) {
    const int clamped_stats = std::max(1, std::min(stats_height, 10));
    auto root = make_vbox();
    root->set_name("root");

    // Prototype: split chat area 50/50 horizontally, then split right side 50/50 vertically.
    auto columns = make_hbox();
    columns->set_name("cognitive_columns");
    columns->set_spec(RegionSpec::flex(1.0f));
    columns->add_leaf("chat", RegionSpec::ratio(0.5f));

    auto right = make_vbox();
    right->set_name("cognitive_right");
    right->set_spec(RegionSpec::flex(1.0f));
    right->add_leaf("tier2", RegionSpec::ratio(0.5f));
    right->add_leaf("tier3", RegionSpec::flex(1.0f));
    columns->add(right);

    root->add(columns);
    root->add_leaf("stats", RegionSpec::fixed(clamped_stats, 1, 10));
    root->add_leaf("input", RegionSpec::fixed(layout::INPUT_HEIGHT, 1, 2));
    return root;
}

inline std::shared_ptr<LayoutNode> classic_chat(int stats_height = layout::STATS_HEIGHT) {
    const int clamped_stats = std::max(1, std::min(stats_height, 10));
    auto root = make_vbox();
    root->set_name("root");
    root->add_leaf("chat",  RegionSpec::flex(1.0f, layout::MIN_CHAT_HEIGHT));
    root->add_leaf("stats", RegionSpec::fixed(clamped_stats, 1, 10));
    root->add_leaf("input", RegionSpec::fixed(layout::INPUT_HEIGHT, 1, 2));
    return root;
}

} // namespace simulacrum::ui::presets
