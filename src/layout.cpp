#include "layout.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace igris::engine {

namespace {

std::string collapse_ws(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    bool prev_ws = true;
    for (unsigned char c : sv) {
        if (std::isspace(c)) {
            if (!prev_ws) { out.push_back(' '); prev_ws = true; }
        } else {
            out.push_back(static_cast<char>(c));
            prev_ws = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

void layout_node(const DomNode& node,
                 const Stylesheet& sheet,
                 int x,
                 int& cursor_y,
                 int avail_w,
                 const std::string& inherited_href,
                 std::vector<LayoutBox>& out) {
    if (node.type == NodeType::Comment) return;
    if (node.type == NodeType::Document) {
        for (const auto& ch : node.children) {
            if (ch) layout_node(*ch, sheet, x, cursor_y, avail_w, inherited_href, out);
        }
        return;
    }
    if (node.type == NodeType::Text) {
        const std::string text = collapse_ws(node.text);
        if (text.empty()) return;
        const int w = std::max(10, avail_w);
        std::size_t pos = 0;
        while (pos < text.size()) {
            while (pos < text.size() && text[pos] == ' ') ++pos;
            if (pos >= text.size()) break;
            std::size_t len = std::min<std::size_t>(static_cast<std::size_t>(w), text.size() - pos);
            if (pos + len < text.size()) {
                const auto sp = text.rfind(' ', pos + len);
                if (sp != std::string::npos && sp > pos) len = sp - pos;
            }
            LayoutBox box;
            box.x = x;
            box.y = cursor_y;
            box.width = static_cast<int>(len);
            box.height = 1;
            box.node = &node;
            box.text = text.substr(pos, len);
            box.href = inherited_href;
            out.push_back(std::move(box));
            ++cursor_y;
            pos += len;
        }
        return;
    }

    const ComputedStyle st = compute_style(node, sheet);
    if (st.display == Display::None) return;

    const std::string href = (node.tag == "a" && !node.get_attr("href").empty())
                                 ? node.get_attr("href")
                                 : inherited_href;

    if (st.display == Display::Block) {
        cursor_y += st.margin_top;
        const int start_y = cursor_y;
        const int inner_x = x + st.padding_left;
        const int inner_w = std::max(10, avail_w - st.padding_left);

        if (node.tag == "hr") {
            LayoutBox rule;
            rule.x = x;
            rule.y = cursor_y++;
            rule.width = avail_w;
            rule.height = 1;
            rule.node = &node;
            rule.style = st;
            rule.text = std::string(static_cast<std::size_t>(std::max(1, avail_w)), '-');
            out.push_back(std::move(rule));
        } else {
            for (const auto& ch : node.children) {
                if (ch) layout_node(*ch, sheet, inner_x, cursor_y, inner_w, href, out);
            }
        }
        if (cursor_y == start_y && node.children.empty()) {
            // Empty block element takes no vertical space
        }
        cursor_y += st.margin_bottom;
    } else {
        for (const auto& ch : node.children) {
            if (ch) layout_node(*ch, sheet, x, cursor_y, avail_w, href, out);
        }
    }
}

} // namespace

const LayoutBox* LayoutDocument::hit_test(int x, int y) const {
    for (auto it = boxes.rbegin(); it != boxes.rend(); ++it) {
        if (y >= it->y && y < it->y + it->height &&
            x >= it->x && x < it->x + it->width) {
            return &(*it);
        }
    }
    return nullptr;
}

LayoutDocument compute_layout(const DomNode& root, const Stylesheet& sheet, int viewport_width) {
    LayoutDocument doc;
    doc.viewport_width = std::max(20, viewport_width);
    int cursor_y = 0;
    layout_node(root, sheet, 0, cursor_y, doc.viewport_width, "", doc.boxes);
    doc.total_height = cursor_y;
    return doc;
}

} // namespace igris::engine
