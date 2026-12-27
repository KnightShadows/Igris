#pragma once

#include "css.hpp"
#include "dom.hpp"

#include <string>
#include <vector>

namespace igris::engine {

struct LayoutBox {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    const DomNode* node = nullptr;
    ComputedStyle style;
    std::string text;
    std::string href;
    std::vector<LayoutBox> children;
};

struct LayoutDocument {
    int viewport_width = 88;
    int total_height = 0;
    std::vector<LayoutBox> boxes;

    // Hit-test a (col, row) coordinate against laid-out boxes (for mouse clicks / link picking).
    const LayoutBox* hit_test(int x, int y) const;
};

// Compute a block/inline box layout tree from a DOM + Stylesheet for the given viewport width.
LayoutDocument compute_layout(const DomNode& root, const Stylesheet& sheet, int viewport_width = 88);

} // namespace igris::engine
