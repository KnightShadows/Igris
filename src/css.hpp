#pragma once

#include "dom.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace igris::engine {

struct Rgb {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    bool set = false;
};

enum class Display {
    Block,
    Inline,
    None
};

struct ComputedStyle {
    Display display = Display::Inline;
    Rgb color;
    Rgb bg_color;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    int margin_top = 0;
    int margin_bottom = 0;
    int padding_left = 0;
};

struct CssDeclaration {
    std::string property;
    std::string value;
};

struct CssRule {
    std::string selector; // supports tag, .class, #id, or comma-separated list
    int specificity = 0;  // #id = 100, .class = 10, tag = 1
    std::vector<CssDeclaration> declarations;
};

struct Stylesheet {
    std::vector<CssRule> rules;
};

// Parse CSS text (from <style> blocks or external stylesheets).
Stylesheet parse_css(std::string_view css);

// Parse CSS hex (#rgb/#rrggbb) or common named colors.
Rgb parse_color(std::string_view value);

// Compute cascaded style for a DOM element (UA defaults + stylesheet rules + inline style="").
ComputedStyle compute_style(const DomNode& el, const Stylesheet& sheet);

} // namespace igris::engine
