#include "display_list.hpp"

#include <unordered_map>

namespace igris::engine {

DisplayList build_display_list(const LayoutDocument& layout) {
    DisplayList dl;
    dl.viewport_width = layout.viewport_width;
    dl.content_height = layout.total_height;
    dl.items.reserve(layout.boxes.size());

    std::unordered_map<std::string, int> link_ids;

    for (const auto& box : layout.boxes) {
        DisplayItem item;
        item.x = box.x;
        item.y = box.y;
        item.width = box.width;
        item.text = box.text;
        item.fg = box.style.color;
        item.bg = box.style.bg_color;
        item.bold = box.style.bold;
        item.italic = box.style.italic;
        item.underline = box.style.underline;

        if (box.node && box.node->type == NodeType::Element && box.node->tag == "hr") {
            item.kind = DisplayItemKind::Rule;
        } else if (!box.href.empty()) {
            item.kind = DisplayItemKind::Link;
            item.href = box.href;
            item.underline = true;
            auto it = link_ids.find(box.href);
            if (it == link_ids.end() && dl.links.size() < 99) {
                const int id = static_cast<int>(dl.links.size()) + 1;
                link_ids[box.href] = id;
                dl.links.push_back(box.href);
            }
        } else {
            item.kind = DisplayItemKind::TextRun;
        }

        dl.items.push_back(std::move(item));
    }

    return dl;
}

} // namespace igris::engine
