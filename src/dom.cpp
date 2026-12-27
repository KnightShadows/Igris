#include "dom.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_set>

namespace igris::engine {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool is_void_element(const std::string& tag) {
    static const std::unordered_set<std::string_view> kVoid = {
        "area", "base", "br", "col", "embed", "hr", "img", "input",
        "link", "meta", "param", "source", "track", "wbr"
    };
    return kVoid.contains(tag);
}

bool is_raw_text_element(const std::string& tag) {
    return tag == "script" || tag == "style";
}

std::string decode_entities_basic(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '&') {
            const auto semi = sv.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 10) {
                const std::string ent(sv.data() + i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos" || ent == "#39" || ent == "#x27") { out.push_back('\''); i = semi; continue; }
                if (ent == "nbsp") { out.push_back(' '); i = semi; continue; }
            }
        }
        out.push_back(sv[i]);
    }
    return out;
}

void parse_attributes(const std::string& attr_str, std::unordered_map<std::string, std::string>& out) {
    std::size_t i = 0;
    const std::size_t n = attr_str.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(attr_str[i]))) ++i;
        if (i >= n || attr_str[i] == '/') break;
        const std::size_t name_start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(attr_str[i])) &&
               attr_str[i] != '=' && attr_str[i] != '/') ++i;
        if (i == name_start) { ++i; continue; }
        const std::string name = to_lower_ascii(attr_str.substr(name_start, i - name_start));

        while (i < n && std::isspace(static_cast<unsigned char>(attr_str[i]))) ++i;
        std::string val;
        if (i < n && attr_str[i] == '=') {
            ++i;
            while (i < n && std::isspace(static_cast<unsigned char>(attr_str[i]))) ++i;
            if (i < n && (attr_str[i] == '"' || attr_str[i] == '\'')) {
                const char q = attr_str[i++];
                const std::size_t v_start = i;
                while (i < n && attr_str[i] != q) ++i;
                val = decode_entities_basic(attr_str.substr(v_start, i - v_start));
                if (i < n) ++i;
            } else {
                const std::size_t v_start = i;
                while (i < n && !std::isspace(static_cast<unsigned char>(attr_str[i]))) ++i;
                val = decode_entities_basic(attr_str.substr(v_start, i - v_start));
            }
        }
        out[name] = std::move(val);
    }
}

void collect_inner_text(const DomNode& node, std::string& out) {
    if (node.type == NodeType::Text) {
        out += node.text;
        return;
    }
    if (node.type == NodeType::Element && (node.tag == "script" || node.tag == "style")) return;
    for (const auto& ch : node.children) {
        if (ch) collect_inner_text(*ch, out);
    }
}

void collect_tag_rec(const std::shared_ptr<DomNode>& node,
                     std::string_view tag_name,
                     std::vector<std::shared_ptr<DomNode>>& out) {
    if (!node) return;
    if (node->type == NodeType::Element && node->tag == tag_name) out.push_back(node);
    for (const auto& ch : node->children) collect_tag_rec(ch, tag_name, out);
}

std::shared_ptr<DomNode> find_id_rec(const std::shared_ptr<DomNode>& node, std::string_view id) {
    if (!node) return nullptr;
    if (node->type == NodeType::Element && node->get_attr("id") == id) return node;
    for (const auto& ch : node->children) {
        if (auto found = find_id_rec(ch, id)) return found;
    }
    return nullptr;
}

void collect_class_rec(const std::shared_ptr<DomNode>& node,
                       std::string_view cls,
                       std::vector<std::shared_ptr<DomNode>>& out) {
    if (!node) return;
    if (node->type == NodeType::Element && node->has_class(cls)) out.push_back(node);
    for (const auto& ch : node->children) collect_class_rec(ch, cls, out);
}

void collect_styles_rec(const DomNode& node, std::string& out) {
    if (node.type == NodeType::Element && node.tag == "style") {
        for (const auto& ch : node.children) {
            if (ch && ch->type == NodeType::Text) {
                out += ch->text;
                out.push_back('\n');
            }
        }
        return;
    }
    for (const auto& ch : node.children) {
        if (ch) collect_styles_rec(*ch, out);
    }
}

} // namespace

std::string DomNode::get_attr(std::string_view name) const {
    auto it = attrs.find(to_lower_ascii(name));
    return (it == attrs.end()) ? "" : it->second;
}

bool DomNode::has_class(std::string_view cls) const {
    const std::string val = get_attr("class");
    if (val.empty()) return false;
    std::istringstream iss(val);
    std::string token;
    while (iss >> token) {
        if (token == cls) return true;
    }
    return false;
}

std::string DomNode::inner_text() const {
    std::string out;
    collect_inner_text(*this, out);
    return out;
}

std::vector<std::shared_ptr<DomNode>> DomNode::query_tag(std::string_view tag_name) const {
    const std::string t = to_lower_ascii(tag_name);
    std::vector<std::shared_ptr<DomNode>> out;
    for (const auto& ch : children) collect_tag_rec(ch, t, out);
    return out;
}

std::shared_ptr<DomNode> DomNode::query_id(std::string_view id) const {
    for (const auto& ch : children) {
        if (auto found = find_id_rec(ch, id)) return found;
    }
    return nullptr;
}

std::vector<std::shared_ptr<DomNode>> DomNode::query_class(std::string_view cls) const {
    std::vector<std::shared_ptr<DomNode>> out;
    for (const auto& ch : children) collect_class_rec(ch, cls, out);
    return out;
}

std::shared_ptr<DomNode> parse_dom(std::string_view html) {
    auto root = std::make_shared<DomNode>();
    root->type = NodeType::Document;
    root->tag = "#document";

    std::vector<DomNode*> stack;
    stack.push_back(root.get());

    std::size_t i = 0;
    const std::size_t n = html.size();

    auto append_text = [&](std::string_view raw) {
        if (raw.empty()) return;
        std::string txt = decode_entities_basic(raw);
        if (txt.empty()) return;
        auto node = std::make_shared<DomNode>();
        node->type = NodeType::Text;
        node->text = std::move(txt);
        node->parent = stack.back();
        stack.back()->children.push_back(std::move(node));
    };

    while (i < n) {
        if (html[i] == '<') {
            // Comment
            if (i + 3 < n && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
                const auto end_c = html.find("-->", i + 4);
                i = (end_c == std::string_view::npos) ? n : (end_c + 3);
                continue;
            }
            // DOCTYPE or declaration
            if (i + 1 < n && html[i + 1] == '!') {
                const auto gt = html.find('>', i + 2);
                i = (gt == std::string_view::npos) ? n : (gt + 1);
                continue;
            }

            const auto gt = html.find('>', i + 1);
            if (gt == std::string_view::npos) {
                append_text(html.substr(i));
                break;
            }
            const std::string raw_tag(html.data() + i + 1, gt - i - 1);
            i = gt + 1;
            if (raw_tag.empty()) continue;

            const bool closing = (raw_tag.front() == '/');
            std::size_t p = closing ? 1 : 0;
            while (p < raw_tag.size() && std::isspace(static_cast<unsigned char>(raw_tag[p]))) ++p;
            const std::size_t name_start = p;
            while (p < raw_tag.size() && (std::isalnum(static_cast<unsigned char>(raw_tag[p])) ||
                   raw_tag[p] == '-' || raw_tag[p] == ':' || raw_tag[p] == '_')) ++p;
            const std::string tag = to_lower_ascii(raw_tag.substr(name_start, p - name_start));
            if (tag.empty()) continue;

            if (closing) {
                // Pop up to matching open element if present
                for (std::size_t k = stack.size(); k > 1; --k) {
                    if (stack[k - 1]->tag == tag) {
                        stack.resize(k - 1);
                        break;
                    }
                }
                continue;
            }

            const bool self_closing = (!raw_tag.empty() && raw_tag.back() == '/') || is_void_element(tag);
            auto el = std::make_shared<DomNode>();
            el->type = NodeType::Element;
            el->tag = tag;
            el->parent = stack.back();
            if (p < raw_tag.size()) {
                parse_attributes(raw_tag.substr(p), el->attrs);
            }
            DomNode* raw_el = el.get();
            stack.back()->children.push_back(std::move(el));

            if (!self_closing) {
                if (is_raw_text_element(tag)) {
                    const std::string close_pat = "</" + tag;
                    std::size_t scan = i;
                    std::size_t close_pos = std::string_view::npos;
                    while (scan < n) {
                        const auto found = html.find(close_pat, scan);
                        if (found == std::string_view::npos) break;
                        const std::size_t after = found + close_pat.size();
                        if (after < n && (html[after] == '>' || std::isspace(static_cast<unsigned char>(html[after])))) {
                            close_pos = found;
                            break;
                        }
                        scan = after;
                    }
                    const std::size_t end_raw = (close_pos == std::string_view::npos) ? n : close_pos;
                    if (end_raw > i) {
                        auto tnode = std::make_shared<DomNode>();
                        tnode->type = NodeType::Text;
                        tnode->text = std::string(html.data() + i, end_raw - i);
                        tnode->parent = raw_el;
                        raw_el->children.push_back(std::move(tnode));
                    }
                    if (close_pos != std::string_view::npos) {
                        const auto cgt = html.find('>', close_pos);
                        i = (cgt == std::string_view::npos) ? n : (cgt + 1);
                    } else {
                        i = n;
                    }
                } else {
                    stack.push_back(raw_el);
                }
            }
            continue;
        }

        const auto next_lt = html.find('<', i);
        const std::size_t end = (next_lt == std::string_view::npos) ? n : next_lt;
        append_text(std::string(html.data() + i, end - i));
        i = end;
    }

    return root;
}

std::string collect_stylesheets(const DomNode& root) {
    std::string out;
    collect_styles_rec(root, out);
    return out;
}

} // namespace igris::engine
