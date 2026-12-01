#pragma once

namespace simulacrum::ui {

struct WindowRect {
    int y = 0, x = 0, height = 0, width = 0;
    int bottom() const { return y + height; }
    int right()  const { return x + width; }
    bool valid() const { return height > 0 && width > 0; }
    bool contains(int py, int px) const {
        return py >= y && py < y + height && px >= x && px < x + width;
    }
    bool operator==(const WindowRect& o) const {
        return y == o.y && x == o.x && height == o.height && width == o.width;
    }
    bool operator!=(const WindowRect& o) const { return !(*this == o); }
};

struct RegionSpec {
    enum class Sizing { Fixed, Ratio, Flex };

    Sizing sizing      = Sizing::Fixed;
    int    fixed_size  = 0;
    float  ratio_      = 0.0f;     // ← PERBAIKAN: Tambahkan underscore
    float  flex_weight = 1.0f;
    int    min_size    = 0;
    int    max_size    = 0;

    // Factory helpers
    static RegionSpec fixed(int size, int min_s = 0, int max_s = 0) {
        return {Sizing::Fixed, size, 0.0f, 1.0f, min_s, max_s};
    }
    static RegionSpec ratio(float r, int min_s = 0, int max_s = 0) {
        return {Sizing::Ratio, 0, r, 1.0f, min_s, max_s};
    }
    static RegionSpec flex(float weight = 1.0f, int min_s = 0, int max_s = 0) {
        return {Sizing::Flex, 0, 0.0f, weight, min_s, max_s};
    }

    // Resolve ke ukuran absolut
    int resolve(int available) const {
        int computed = 0;
        switch (sizing) {
            case Sizing::Fixed: computed = fixed_size; break;
            case Sizing::Ratio: computed = static_cast<int>(ratio_ * available); break; // ← PERBAIKAN: Gunakan ratio_
            case Sizing::Flex:  computed = 0;
        }
        return apply_constraints(computed);
    }

    int apply_constraints(int value) const {
        if (min_size > 0 && value < min_size) value = min_size;
        if (max_size > 0 && value > max_size) value = max_size;
        return value < 0 ? 0 : value;
    }
};

} // namespace simulacrum::ui