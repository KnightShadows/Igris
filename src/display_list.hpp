#pragma once

#include "css.hpp"
#include "layout.hpp"

#include <string>
#include <vector>

namespace igris::engine {

enum class DisplayItemKind {
    TextRun,
    Rule,
    Link
};

struct DisplayItem {
    DisplayItemKind kind = DisplayItemKind::TextRun;
    int x = 0;
    int y = 0;
    int width = 0;
    std::string text;
    std::string href;
    Rgb fg;
    Rgb bg;
    bool bold = false;
    bool italic = false;
    bool underline = false;
};

struct DisplayList {
    int viewport_width = 88;
    int content_height = 0;
    std::vector<DisplayItem> items;
    std::vector<std::string> links; // 1-based index corresponds to [1], [2], ...
};

// Compile a LayoutDocument into a backend-agnostic DisplayList.
// Renderers (current ANSI TUI or FTXUI) consume DisplayList without touching DOM or CSS.
DisplayList build_display_list(const LayoutDocument& layout);

} // namespace igris::engine
