#include "css.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace igris::engine {

namespace {

std::string trim_lower(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool is_default_block(const std::string& tag) {
    return tag == "html" || tag == "body" || tag == "div" || tag == "p" ||
           tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" ||
           tag == "h5" || tag == "h6" || tag == "section" || tag == "article" ||
           tag == "main" || tag == "header" || tag == "footer" || tag == "nav" ||
           tag == "ul" || tag == "ol" || tag == "li" || tag == "blockquote" ||
           tag == "pre" || tag == "table" || tag == "tr" || tag == "hr" || tag == "form";
}

bool selector_matches(const std::string& selector, const DomNode& el) {
    if (selector.empty() || el.type != NodeType::Element) return false;
    if (selector == "*") return true;
    if (selector.front() == '#') return el.get_attr("id") == selector.substr(1);
    if (selector.front() == '.') return el.has_class(selector.substr(1));
    return el.tag == selector;
}

int calc_specificity(const std::string& selector) {
    if (selector.empty() || selector == "*") return 0;
    if (selector.front() == '#') return 100;
    if (selector.front() == '.') return 10;
    return 1;
}

void apply_declaration(ComputedStyle& st, const std::string& prop, const std::string& val) {
    if (prop == "display") {
        if (val == "none") st.display = Display::None;
        else if (val == "block" || val == "flex" || val == "grid" || val == "list-item") st.display = Display::Block;
        else if (val == "inline" || val == "inline-block") st.display = Display::Inline;
    } else if (prop == "color") {
        const Rgb c = parse_color(val);
        if (c.set) st.color = c;
    } else if (prop == "background-color" || prop == "background") {
        const Rgb c = parse_color(val);
        if (c.set) st.bg_color = c;
    } else if (prop == "font-weight") {
        st.bold = (val == "bold" || val == "700" || val == "800" || val == "900");
    } else if (prop == "font-style") {
        st.italic = (val == "italic");
    } else if (prop == "text-decoration") {
        st.underline = (val.find("underline") != std::string::npos);
    } else if (prop == "visibility" && val == "hidden") {
        st.display = Display::None;
    }
}

std::vector<CssDeclaration> parse_declarations(std::string_view block) {
    std::vector<CssDeclaration> decls;
    std::size_t pos = 0;
    while (pos < block.size()) {
        const auto semi = block.find(';', pos);
        const std::size_t end = (semi == std::string_view::npos) ? block.size() : semi;
        const std::string item(block.data() + pos, end - pos);
        pos = (semi == std::string_view::npos) ? block.size() : (semi + 1);

        const auto colon = item.find(':');
        if (colon == std::string::npos) continue;
        const std::string prop = trim_lower(item.substr(0, colon));
        const std::string val = trim_lower(item.substr(colon + 1));
        if (!prop.empty() && !val.empty()) {
            decls.push_back(CssDeclaration{prop, val});
        }
    }
    return decls;
}

} // namespace

Rgb parse_color(std::string_view value) {
    const std::string v = trim_lower(value);
    if (v.empty()) return {};

    if (v.front() == '#') {
        if (v.size() == 4) {
            const int r = hex_digit(v[1]), g = hex_digit(v[2]), b = hex_digit(v[3]);
            if (r >= 0 && g >= 0 && b >= 0) {
                return Rgb{static_cast<std::uint8_t>(r * 17), static_cast<std::uint8_t>(g * 17), static_cast<std::uint8_t>(b * 17), true};
            }
        } else if (v.size() == 7) {
            const int r1 = hex_digit(v[1]), r2 = hex_digit(v[2]);
            const int g1 = hex_digit(v[3]), g2 = hex_digit(v[4]);
            const int b1 = hex_digit(v[5]), b2 = hex_digit(v[6]);
            if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
                return Rgb{static_cast<std::uint8_t>(r1 * 16 + r2), static_cast<std::uint8_t>(g1 * 16 + g2), static_cast<std::uint8_t>(b1 * 16 + b2), true};
            }
        }
        return {};
    }

    if (v == "black") return Rgb{0, 0, 0, true};
    if (v == "white") return Rgb{255, 255, 255, true};
    if (v == "red") return Rgb{225, 58, 72, true};
    if (v == "green") return Rgb{92, 192, 138, true};
    if (v == "blue") return Rgb{138, 180, 248, true};
    if (v == "yellow") return Rgb{245, 195, 85, true};
    if (v == "gray" || v == "grey") return Rgb{135, 142, 160, true};
    if (v == "orange") return Rgb{240, 150, 70, true};
    return {};
}

Stylesheet parse_css(std::string_view css) {
    Stylesheet sheet;
    std::size_t i = 0;
    const std::size_t n = css.size();

    while (i < n) {
        // Strip /* ... */ comments
        if (i + 1 < n && css[i] == '/' && css[i + 1] == '*') {
            const auto end_c = css.find("*/", i + 2);
            i = (end_c == std::string_view::npos) ? n : (end_c + 2);
            continue;
        }
        const auto open_b = css.find('{', i);
        if (open_b == std::string_view::npos) break;
        const auto close_b = css.find('}', open_b + 1);
        if (close_b == std::string_view::npos) break;

        const std::string raw_sel(css.data() + i, open_b - i);
        const std::string decl_block(css.data() + open_b + 1, close_b - open_b - 1);
        i = close_b + 1;

        const auto decls = parse_declarations(decl_block);
        if (decls.empty()) continue;

        // Split comma-separated selectors
        std::size_t sp = 0;
        while (sp < raw_sel.size()) {
            const auto comma = raw_sel.find(',', sp);
            const std::size_t send = (comma == std::string::npos) ? raw_sel.size() : comma;
            const std::string sel = trim_lower(raw_sel.substr(sp, send - sp));
            sp = (comma == std::string::npos) ? raw_sel.size() : (comma + 1);
            if (!sel.empty()) {
                sheet.rules.push_back(CssRule{sel, calc_specificity(sel), decls});
            }
        }
    }
    return sheet;
}

ComputedStyle compute_style(const DomNode& el, const Stylesheet& sheet) {
    ComputedStyle st;
    if (el.tag == "script" || el.tag == "style" || el.tag == "head" || el.tag == "meta" || el.tag == "link") {
        st.display = Display::None;
        return st;
    }

    st.display = is_default_block(el.tag) ? Display::Block : Display::Inline;
    if (el.tag == "h1" || el.tag == "h2" || el.tag == "h3" || el.tag == "strong" || el.tag == "b" || el.tag == "th") {
        st.bold = true;
    }
    if (el.tag == "em" || el.tag == "i" || el.tag == "blockquote") {
        st.italic = true;
    }
    if (el.tag == "a" || el.tag == "u") {
        st.underline = true;
        st.color = Rgb{138, 180, 248, true};
    }
    if (el.tag == "p" || el.tag == "h1" || el.tag == "h2" || el.tag == "blockquote" || el.tag == "pre") {
        st.margin_top = 1;
        st.margin_bottom = 1;
    }
    if (el.tag == "blockquote" || el.tag == "li") {
        st.padding_left = 2;
    }

    // Collect matching stylesheet rules and apply sorted by specificity
    struct Matched {
        const CssRule* rule = nullptr;
        std::size_t order = 0;
    };
    std::vector<Matched> matched;
    for (std::size_t idx = 0; idx < sheet.rules.size(); ++idx) {
        if (selector_matches(sheet.rules[idx].selector, el)) {
            matched.push_back(Matched{&sheet.rules[idx], idx});
        }
    }
    std::stable_sort(matched.begin(), matched.end(), [](const Matched& a, const Matched& b) {
        if (a.rule->specificity != b.rule->specificity) return a.rule->specificity < b.rule->specificity;
        return a.order < b.order;
    });
    for (const auto& m : matched) {
        for (const auto& d : m.rule->declarations) apply_declaration(st, d.property, d.value);
    }

    // Inline style="" always wins
    const std::string inline_style = el.get_attr("style");
    if (!inline_style.empty()) {
        for (const auto& d : parse_declarations(inline_style)) apply_declaration(st, d.property, d.value);
    }
    return st;
}

} // namespace igris::engine
