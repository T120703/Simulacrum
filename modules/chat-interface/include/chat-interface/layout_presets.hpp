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
