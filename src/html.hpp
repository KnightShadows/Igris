#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace scout {

struct HtmlLink {
    int index = 0;      // 1-based link number shown as [1], [2], ...
    std::string text;
    std::string url;
};

enum class RenderedLineKind {
    Normal,
    Heading,
    SubHeading,
    Quote,
    Code,
    ListItem,
    TableRow,
    Image,
    RawAnsi,
    Rule
};

struct RenderedLine {
    RenderedLineKind kind = RenderedLineKind::Normal;
    std::string text;
};

struct ParsedPage {
    std::string title;
    std::vector<RenderedLine> lines;
    std::vector<HtmlLink> links;
};

// Fast single-pass HTML -> rich terminal lines + numbered links parser.
ParsedPage parse_html(std::string_view html,
                      std::string_view base_url,
                      int wrap_width = 88);

} // namespace scout
