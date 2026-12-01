// modules/chat-interface/include/chat-interface/layout_node.hpp
#pragma once

#include "chat-interface/region_spec.hpp"
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::ui {

// =========================================================================
// LAYOUT NODE — Base class untuk semua node layout
// =========================================================================
class LayoutNode {
public:
    using Ptr = std::shared_ptr<LayoutNode>;

    virtual ~LayoutNode() = default;

    // =====================================================================
    // LAYOUT COMPUTATION (2-pass algorithm)
    // =====================================================================
    void layout(const WindowRect& available);

    // =====================================================================
    // QUERY API
    // =====================================================================
    const WindowRect& rect() const { return rect_; }
    const std::string& name() const { return name_; }

    // Cari node by name (depth-first)
    LayoutNode* find(const std::string& name);
    const LayoutNode* find(const std::string& name) const;

    // Collect semua leaf nodes (untuk window creation)
    std::vector<LayoutNode*> leaves();
    std::vector<const LayoutNode*> leaves() const;

    // =====================================================================
    // CONFIGURATION
    // =====================================================================
    void set_name(const std::string& n) { name_ = n; }
    void set_spec(const RegionSpec& s)  { spec_ = s; }
    const RegionSpec& spec() const      { return spec_; }

    void set_padding(int p) { padding_ = p; }
    void set_margin(int m)  { margin_ = m; }
    int padding() const { return padding_; }
    int margin()  const { return margin_; }

protected:
    LayoutNode() = default;

    // Override di subclass
    virtual void measure(const WindowRect& available) = 0;
    virtual void arrange() = 0;

    std::string name_;
    RegionSpec  spec_;
    WindowRect  rect_;
    int         padding_ = 0;
    int         margin_  = 0;
};

// =========================================================================
// LEAF NODE — Terminal node (representasi window)
// =========================================================================
class Leaf : public LayoutNode {
public:
    explicit Leaf(std::string name = "", RegionSpec spec = RegionSpec::fixed(1)) {
        name_ = std::move(name);
        spec_ = spec;
    }

protected:
    void measure(const WindowRect& available) override;
    void arrange() override {}
};

// =========================================================================
// CONTAINER — Base class untuk VBox/HBox
// =========================================================================
class Container : public LayoutNode {
public:
    Container() = default;

    Container& add(LayoutNode::Ptr child) {
        if (child) children_.push_back(std::move(child));
        return *this;
    }

    Container& add_leaf(const std::string& name, RegionSpec spec) {
        return add(std::make_shared<Leaf>(name, spec));
    }

    const std::vector<LayoutNode::Ptr>& children() const { return children_; }
    size_t child_count() const { return children_.size(); }

protected:
    std::vector<LayoutNode::Ptr> children_;
};

// =========================================================================
// VBOX — Stack vertikal (atas → bawah)
// =========================================================================
class VBox : public Container {
public:
    int spacing() const { return spacing_; }
    void set_spacing(int s) { spacing_ = s; }

protected:
    void measure(const WindowRect& available) override;
    void arrange() override;

private:
    int spacing_ = 0;
};

// =========================================================================
// HBOX — Stack horizontal (kiri → kanan)
// =========================================================================
class HBox : public Container {
public:
    int spacing() const { return spacing_; }
    void set_spacing(int s) { spacing_ = s; }

protected:
    void measure(const WindowRect& available) override;
    void arrange() override;

private:
    int spacing_ = 0;
};

// =========================================================================
// FACTORY HELPERS
// =========================================================================
inline std::shared_ptr<VBox> make_vbox() { return std::make_shared<VBox>(); }
inline std::shared_ptr<HBox> make_hbox() { return std::make_shared<HBox>(); }
inline std::shared_ptr<Leaf> make_leaf(const std::string& name,
                                        RegionSpec spec = RegionSpec::fixed(1)) {
    return std::make_shared<Leaf>(name, spec);
}

} // namespace simulacrum::ui