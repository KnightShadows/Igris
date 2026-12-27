#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace igris::engine {

enum class NodeType {
    Document,
    Element,
    Text,
    Comment
};

struct DomNode {
    NodeType type = NodeType::Element;
    std::string tag; // lowercase element tag name (empty for Text/Comment/Document)
    std::string text; // text content for Text/Comment
    std::unordered_map<std::string, std::string> attrs;
    std::vector<std::shared_ptr<DomNode>> children;
    DomNode* parent = nullptr;

    std::string get_attr(std::string_view name) const;
    bool has_class(std::string_view cls) const;
    std::string inner_text() const;

    std::vector<std::shared_ptr<DomNode>> query_tag(std::string_view tag_name) const;
    std::shared_ptr<DomNode> query_id(std::string_view id) const;
    std::vector<std::shared_ptr<DomNode>> query_class(std::string_view cls) const;
};

// Real HTML tokenizer & DOM tree builder (handles void elements, nested tags, comments, entities, scripts/styles).
std::shared_ptr<DomNode> parse_dom(std::string_view html);

// Extract combined text of all <style> elements in the DOM.
std::string collect_stylesheets(const DomNode& root);

} // namespace igris::engine
