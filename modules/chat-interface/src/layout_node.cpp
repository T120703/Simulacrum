// modules/chat-interface/src/layout_node.cpp
#include "chat-interface/layout_node.hpp"
#include <algorithm>

namespace simulacrum::ui {

// =========================================================================
// BASE CLASS
// =========================================================================
void LayoutNode::layout(const WindowRect& available) {
    rect_ = available;
    measure(available);
    arrange();
}

LayoutNode* LayoutNode::find(const std::string& name) {
    if (name_ == name) return this;
    if (auto* c = dynamic_cast<Container*>(this)) {
        for (auto& child : c->children()) {
            if (auto* found = child->find(name)) return found;
        }
    }
    return nullptr;
}

const LayoutNode* LayoutNode::find(const std::string& name) const {
    return const_cast<LayoutNode*>(this)->find(name);
}

std::vector<LayoutNode*> LayoutNode::leaves() {
    std::vector<LayoutNode*> result;
    if (auto* c = dynamic_cast<Container*>(this)) {
        for (auto& child : c->children()) {
            auto child_leaves = child->leaves();
            result.insert(result.end(), child_leaves.begin(), child_leaves.end());
        }
    } else {
        result.push_back(this);
    }
    return result;
}

std::vector<const LayoutNode*> LayoutNode::leaves() const {
    std::vector<const LayoutNode*> result;
    if (auto* c = dynamic_cast<const Container*>(this)) {
        for (const auto& child : c->children()) {
            auto child_leaves = child->leaves();
            result.insert(result.end(), child_leaves.begin(), child_leaves.end());
        }
    } else {
        result.push_back(this);
    }
    return result;
}

// =========================================================================
// LEAF
// =========================================================================
void Leaf::measure(const WindowRect& available) {
    // Leaf menerima ukuran dari parent (sudah di-resolve oleh parent)
    // Parent (VBox/HBox) sudah set ukuran yang benar:
    //   - VBox: child_available = {0, 0, child_height, inner_width}
    //   - HBox: child_available = {0, 0, inner_height, child_width}
    rect_.height = available.height;
    rect_.width  = available.width;
}

// =========================================================================
// VBOX — Vertical Stack
// =========================================================================
void VBox::measure(const WindowRect& available) {
    if (children_.empty()) return;

    int inner_height = available.height - 2 * margin_ - 2 * padding_;
    int inner_width  = available.width  - 2 * margin_ - 2 * padding_;
    if (inner_height < 0) inner_height = 0;
    if (inner_width  < 0) inner_width  = 0;

    int total_spacing = spacing_ * static_cast<int>(children_.size() > 0 ? children_.size() - 1 : 0);
    int usable_height = inner_height - total_spacing;
    if (usable_height < 0) usable_height = 0;

    // === PASS 1: Resolve fixed + ratio ===
    int allocated = 0;
    std::vector<int> child_sizes(children_.size(), 0);
    std::vector<bool> is_flex(children_.size(), false);
    float total_flex_weight = 0.0f;

    for (size_t i = 0; i < children_.size(); ++i) {
        const auto& spec = children_[i]->spec();
        switch (spec.sizing) {
            case RegionSpec::Sizing::Fixed:
            case RegionSpec::Sizing::Ratio:
                child_sizes[i] = spec.resolve(usable_height);
                allocated += child_sizes[i];
                break;
            case RegionSpec::Sizing::Flex:
                is_flex[i] = true;
                total_flex_weight += spec.flex_weight;
                break;
        }
    }

    // === PASS 2: Distribute sisa ke flex ===
    int remaining = usable_height - allocated;
    if (remaining < 0) remaining = 0;

    if (total_flex_weight > 0 && remaining > 0) {
        for (size_t i = 0; i < children_.size(); ++i) {
            if (!is_flex[i]) continue;
            const auto& spec = children_[i]->spec();
            float proportion = spec.flex_weight / total_flex_weight;
            int size = static_cast<int>(remaining * proportion);
            child_sizes[i] = spec.apply_constraints(size);
        }
    } else if (total_flex_weight > 0) {
        for (size_t i = 0; i < children_.size(); ++i) {
            if (!is_flex[i]) continue;
            child_sizes[i] = children_[i]->spec().min_size;
        }
    }

    // === PASS 3: Clamp overflow ===
    int actual_total = 0;
    for (size_t i = 0; i < children_.size(); ++i) actual_total += child_sizes[i];
    actual_total += total_spacing;

    if (actual_total > inner_height) {
        int overflow = actual_total - inner_height;
        int total_flex_size = 0;
        for (size_t i = 0; i < children_.size(); ++i) {
            if (is_flex[i]) total_flex_size += child_sizes[i];
        }
        if (total_flex_size > 0) {
            for (size_t i = 0; i < children_.size(); ++i) {
                if (!is_flex[i]) continue;
                float proportion = static_cast<float>(child_sizes[i]) / total_flex_size;
                int reduction = static_cast<int>(overflow * proportion);
                child_sizes[i] -= reduction;
                if (child_sizes[i] < 1) child_sizes[i] = 1;
            }
        }
    }

    // Propagate ke children (posisi sementara, di-fix di arrange)
    for (size_t i = 0; i < children_.size(); ++i) {
        WindowRect child_available{0, 0, child_sizes[i], inner_width};
        children_[i]->layout(child_available);
    }
}

void VBox::arrange() {
    if (children_.empty()) return;

    int inner_height = rect_.height - 2 * margin_ - 2 * padding_;
    int inner_width  = rect_.width  - 2 * margin_ - 2 * padding_;
    int y = rect_.y + margin_ + padding_;
    int x = rect_.x + margin_ + padding_;

    for (size_t i = 0; i < children_.size(); ++i) {
        auto& child = children_[i];
        WindowRect child_rect = child->rect();
        child_rect.y = y;
        child_rect.x = x;
        child_rect.width = inner_width;
        child_rect.height = std::min(child_rect.height, inner_height - (y - rect_.y - margin_ - padding_));
        if (child_rect.height < 0) child_rect.height = 0;

        child->layout(child_rect);
        y += child_rect.height + spacing_;
    }
}

// =========================================================================
// HBOX — Horizontal Stack
// =========================================================================
void HBox::measure(const WindowRect& available) {
    if (children_.empty()) return;

    int inner_height = available.height - 2 * margin_ - 2 * padding_;
    int inner_width  = available.width  - 2 * margin_ - 2 * padding_;
    if (inner_height < 0) inner_height = 0;
    if (inner_width  < 0) inner_width  = 0;

    int total_spacing = spacing_ * static_cast<int>(children_.size() > 0 ? children_.size() - 1 : 0);
    int usable_width = inner_width - total_spacing;
    if (usable_width < 0) usable_width = 0;

    int allocated = 0;
    std::vector<int> child_sizes(children_.size(), 0);
    std::vector<bool> is_flex(children_.size(), false);
    float total_flex_weight = 0.0f;

    for (size_t i = 0; i < children_.size(); ++i) {
        const auto& spec = children_[i]->spec();
        switch (spec.sizing) {
            case RegionSpec::Sizing::Fixed:
            case RegionSpec::Sizing::Ratio:
                child_sizes[i] = spec.resolve(usable_width);
                allocated += child_sizes[i];
                break;
            case RegionSpec::Sizing::Flex:
                is_flex[i] = true;
                total_flex_weight += spec.flex_weight;
                break;
        }
    }

    int remaining = usable_width - allocated;
    if (remaining < 0) remaining = 0;

    if (total_flex_weight > 0 && remaining > 0) {
        for (size_t i = 0; i < children_.size(); ++i) {
            if (!is_flex[i]) continue;
            const auto& spec = children_[i]->spec();
            float proportion = spec.flex_weight / total_flex_weight;
            int size = static_cast<int>(remaining * proportion);
            child_sizes[i] = spec.apply_constraints(size);
        }
    } else if (total_flex_weight > 0) {
        for (size_t i = 0; i < children_.size(); ++i) {
            if (!is_flex[i]) continue;
            child_sizes[i] = children_[i]->spec().min_size;
        }
    }

    int actual_total = 0;
    for (size_t i = 0; i < children_.size(); ++i) actual_total += child_sizes[i];
    actual_total += total_spacing;

    if (actual_total > inner_width) {
        int overflow = actual_total - inner_width;
        int total_flex_size = 0;
        for (size_t i = 0; i < children_.size(); ++i) {
            if (is_flex[i]) total_flex_size += child_sizes[i];
        }
        if (total_flex_size > 0) {
            for (size_t i = 0; i < children_.size(); ++i) {
                if (!is_flex[i]) continue;
                float proportion = static_cast<float>(child_sizes[i]) / total_flex_size;
                int reduction = static_cast<int>(overflow * proportion);
                child_sizes[i] -= reduction;
                if (child_sizes[i] < 1) child_sizes[i] = 1;
            }
        }
    }

    for (size_t i = 0; i < children_.size(); ++i) {
        WindowRect child_available{0, 0, inner_height, child_sizes[i]};
        children_[i]->layout(child_available);
    }
}

void HBox::arrange() {
    if (children_.empty()) return;

    int inner_height = rect_.height - 2 * margin_ - 2 * padding_;
    int inner_width  = rect_.width  - 2 * margin_ - 2 * padding_;
    int y = rect_.y + margin_ + padding_;
    int x = rect_.x + margin_ + padding_;

    for (size_t i = 0; i < children_.size(); ++i) {
        auto& child = children_[i];
        WindowRect child_rect = child->rect();
        child_rect.y = y;
        child_rect.x = x;
        child_rect.height = inner_height;
        child_rect.width = std::min(child_rect.width, inner_width - (x - rect_.x - margin_ - padding_));
        if (child_rect.width < 0) child_rect.width = 0;

        child->layout(child_rect);
        x += child_rect.width + spacing_;
    }
}

} // namespace simulacrum::ui