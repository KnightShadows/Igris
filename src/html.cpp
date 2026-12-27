#include "html.hpp"
#include "net.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace scout {

namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

void append_utf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(' ');
    }
}

std::string decode_entity(std::string_view ent) {
    if (ent == "amp") return "&";
    if (ent == "lt") return "<";
    if (ent == "gt") return ">";
    if (ent == "quot") return "\"";
    if (ent == "apos" || ent == "#39") return "'";
    if (ent == "nbsp") return " ";
    if (ent == "mdash") return "--";
    if (ent == "ndash") return "-";
    if (ent == "hellip") return "...";
    if (ent == "copy") return "(c)";
    if (ent == "raquo") return ">>";
    if (ent == "laquo") return "<<";
    if (ent == "bull") return "*";
    if (ent.size() >= 2 && ent[0] == '#') {
        unsigned int code = 0;
        if (ent[1] == 'x' || ent[1] == 'X') {
            for (std::size_t i = 2; i < ent.size(); ++i) {
                const char c = ent[i];
                if (c >= '0' && c <= '9') code = code * 16 + static_cast<unsigned>(c - '0');
                else if (c >= 'a' && c <= 'f') code = code * 16 + static_cast<unsigned>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') code = code * 16 + static_cast<unsigned>(c - 'A' + 10);
                else return "";
            }
        } else {
            for (std::size_t i = 1; i < ent.size(); ++i) {
                const char c = ent[i];
                if (c >= '0' && c <= '9') code = code * 10 + static_cast<unsigned>(c - '0');
                else return "";
            }
        }
        std::string res;
        append_utf8(res, code);
        return res;
    }
    return "";
}

std::string extract_attr(const std::string& tag_content, std::string_view attr_name) {
    const std::size_t n = tag_content.size();
    const std::size_t klen = attr_name.size();
    if (n <= klen) return "";

    for (std::size_t i = 0; i + klen < n; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < klen; ++j) {
            if (static_cast<char>(std::tolower(static_cast<unsigned char>(tag_content[i + j]))) != attr_name[j]) {
                match = false;
                break;
            }
        }
        if (!match || tag_content[i + klen] != '=') continue;
        std::size_t pos = i + klen + 1;
        while (pos < n && std::isspace(static_cast<unsigned char>(tag_content[pos]))) ++pos;
        if (pos >= n) return "";
        if (tag_content[pos] == '"' || tag_content[pos] == '\'') {
            const char q = tag_content[pos++];
            const std::size_t end = tag_content.find(q, pos);
            return end == std::string::npos ? tag_content.substr(pos) : tag_content.substr(pos, end - pos);
        }
        std::size_t end = pos;
        while (end < n && !std::isspace(static_cast<unsigned char>(tag_content[end])) && tag_content[end] != '>') ++end;
        return tag_content.substr(pos, end - pos);
    }
    return "";
}

void push_wrapped(std::vector<RenderedLine>& out,
                  const std::string& text,
                  RenderedLineKind kind,
                  int wrap_width) {
    if (wrap_width < 20) wrap_width = 20;
    if (kind == RenderedLineKind::Code) {
        if (static_cast<int>(text.size()) <= wrap_width) out.push_back(RenderedLine{kind, text});
        else out.push_back(RenderedLine{kind, text.substr(0, static_cast<std::size_t>(wrap_width))});
        return;
    }

    std::size_t start = 0;
    while (start < text.size() && text[start] == ' ') ++start;
    std::size_t end_trim = text.size();
    while (end_trim > start && text[end_trim - 1] == ' ') --end_trim;
    if (start >= end_trim) return;

    const std::string clean = text.substr(start, end_trim - start);
    if (static_cast<int>(clean.size()) <= wrap_width) {
        out.push_back(RenderedLine{kind, clean});
        return;
    }

    std::size_t pos = 0;
    while (pos < clean.size()) {
        while (pos < clean.size() && clean[pos] == ' ') ++pos;
        if (pos >= clean.size()) break;
        if (static_cast<int>(clean.size() - pos) <= wrap_width) {
            out.push_back(RenderedLine{kind, clean.substr(pos)});
            break;
        }
        const std::size_t cut = pos + static_cast<std::size_t>(wrap_width);
        std::size_t sp = clean.rfind(' ', cut);
        if (sp == std::string::npos || sp <= pos) sp = cut;
        out.push_back(RenderedLine{kind, clean.substr(pos, sp - pos)});
        pos = sp;
    }
}

bool is_skip_container(const std::string& tag) {
    return tag == "script" || tag == "style" || tag == "noscript" || tag == "svg" || tag == "head" || tag == "template";
}

bool is_block_tag(const std::string& tag) {
    return tag == "p" || tag == "div" || tag == "section" || tag == "article" ||
           tag == "header" || tag == "footer" || tag == "main" || tag == "nav" ||
           tag == "table" || tag == "form";
}

bool is_heading_tag(const std::string& tag) {
    return tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
}

std::string json_unescape_local(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '\\' && i + 1 < sv.size()) {
            const char c = sv[++i];
            if (c == '"' || c == '\\' || c == '/') out.push_back(c);
            else if (c == 'n' || c == 't') out.push_back(' ');
            else if (c == 'r') {}
            else out.push_back(c);
        } else {
            out.push_back(sv[i]);
        }
    }
    return out;
}

std::string find_json_str(std::string_view src, std::size_t from, std::size_t limit, std::string_view needle) {
    const std::size_t pos = src.find(needle, from);
    if (pos == std::string_view::npos || pos >= limit) return "";
    std::size_t i = pos + needle.size();
    std::string raw;
    while (i < limit && i < src.size()) {
        if (src[i] == '\\' && i + 1 < limit && i + 1 < src.size()) {
            raw.push_back(src[i]);
            raw.push_back(src[i + 1]);
            i += 2;
            continue;
        }
        if (src[i] == '"') break;
        raw.push_back(src[i++]);
    }
    return json_unescape_local(raw);
}

std::string extract_meta_tag(std::string_view html, std::string_view key_val) {
    std::size_t pos = 0;
    while ((pos = html.find("<meta", pos)) != std::string_view::npos) {
        const std::size_t gt = html.find('>', pos + 5);
        if (gt == std::string_view::npos) break;
        const std::string tag(html.data() + pos + 5, gt - pos - 5);
        pos = gt + 1;
        const std::string name = to_lower_ascii(extract_attr(tag, "name"));
        const std::string prop = to_lower_ascii(extract_attr(tag, "property"));
        if (name == key_val || prop == key_val) {
            return extract_attr(tag, "content");
        }
    }
    return "";
}

bool extract_youtube_videos(std::string_view html, ParsedPage& page, int wrap_width) {
    if (html.find("ytInitialData") == std::string_view::npos &&
        html.find("videoRenderer") == std::string_view::npos &&
        html.find("richItemRenderer") == std::string_view::npos) {
        return false;
    }

    int added = 0;
    std::size_t pos = 0;
    std::vector<std::string> seen_vids;
    while (added < 30 && (pos = html.find("\"videoId\"", pos)) != std::string_view::npos) {
        pos += 9;
        // Skip optional whitespace and ':'
        while (pos < html.size() && (html[pos] == ' ' || html[pos] == '\t' || html[pos] == ':')) ++pos;
        if (pos >= html.size() || html[pos] != '"') continue;
        const std::size_t vid_start = pos + 1;
        const std::size_t vid_end = html.find('"', vid_start);
        if (vid_end == std::string_view::npos) break;
        const std::size_t vid_len = vid_end - vid_start;
        if (vid_len != 11) { pos = vid_end + 1; continue; } // YouTube video IDs are 11 chars
        const std::string vid(html.data() + vid_start, vid_len);

        // Deduplicate
        bool dup = false;
        for (const auto& s : seen_vids) { if (s == vid) { dup = true; break; } }
        if (dup) { pos = vid_end + 1; continue; }

        const std::size_t chunk_end = std::min<std::size_t>(html.size(), vid_end + 2500);
        std::string title = find_json_str(html, vid_end, chunk_end, "\"title\":{\"runs\":[{\"text\":\"");
        if (title.empty()) title = find_json_str(html, vid_end, chunk_end, "\"title\":{\"simpleText\":\"");
        if (title.empty()) title = find_json_str(html, vid_end, chunk_end, "\"headline\":{\"simpleText\":\"");
        if (title.empty() || title.size() < 3) { pos = vid_end + 1; continue; }

        const std::string channel = find_json_str(html, vid_end, chunk_end, "\"ownerText\":{\"runs\":[{\"text\":\"");
        const std::string views = find_json_str(html, vid_end, chunk_end, "\"shortViewCountText\":{\"simpleText\":\"");

        if (page.links.size() < 99) {
            seen_vids.push_back(vid);
            ++added;
            const int link_num = static_cast<int>(page.links.size()) + 1;
            const std::string url = "https://www.youtube.com/watch?v=" + vid;
            page.links.push_back(HtmlLink{link_num, title, url});

            if (added == 1) {
                page.lines.push_back(RenderedLine{RenderedLineKind::Heading, "YouTube Videos"});
                page.lines.push_back(RenderedLine{RenderedLineKind::Rule, ""});
            }
            push_wrapped(page.lines, "[" + std::to_string(link_num) + "] " + title, RenderedLineKind::SubHeading, wrap_width);
            std::string meta = "    ";
            if (!channel.empty()) meta += channel;
            if (!views.empty()) { if (!channel.empty()) meta += "  |  "; meta += views; }
            if (meta.size() > 4) push_wrapped(page.lines, meta, RenderedLineKind::Quote, wrap_width);
            page.lines.push_back(RenderedLine{RenderedLineKind::Normal, ""});
        }
        pos = vid_end + 1;
    }
    return added > 0;
}

} // namespace

ParsedPage parse_html(std::string_view html, std::string_view base_url, int wrap_width) {
    ParsedPage page;
    page.lines.reserve(std::min<std::size_t>(2048, html.size() / 64 + 16));
    page.links.reserve(64);
    std::string cur;
    cur.reserve(256);
    RenderedLineKind cur_kind = RenderedLineKind::Normal;
    bool prev_space = true;
    int skip_depth = 0;
    bool in_title = false;
    bool in_link = false;
    bool in_pre = false;
    int quote_depth = 0;
    int ol_counter = 0;
    bool in_ol = false;
    bool in_row = false;
    std::string cur_href;
    std::string cur_link_text;

    auto flush = [&](bool add_blank_line) {
        if (!cur.empty()) {
            push_wrapped(page.lines, cur, cur_kind, wrap_width);
            cur.clear();
            prev_space = true;
        }
        if (add_blank_line && !page.lines.empty() && !page.lines.back().text.empty()) {
            page.lines.push_back(RenderedLine{RenderedLineKind::Normal, ""});
        }
    };

    auto push_char = [&](char c) {
        if (in_pre) {
            if (c == '\r') return;
            if (c == '\n') {
                page.lines.push_back(RenderedLine{RenderedLineKind::Code, cur});
                cur.clear();
                return;
            }
            if (c == '\t') cur.append("  ");
            else cur.push_back(c);
            return;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prev_space) {
                if (in_title) page.title.push_back(' ');
                else if (skip_depth == 0) { cur.push_back(' '); if (in_link) cur_link_text.push_back(' '); }
                prev_space = true;
            }
        } else {
            if (in_title) page.title.push_back(c);
            else if (skip_depth == 0) { cur.push_back(c); if (in_link) cur_link_text.push_back(c); }
            prev_space = false;
        }
    };

    std::size_t i = 0;
    const std::size_t n = html.size();
    while (i < n) {
        if (html[i] == '<') {
            if (i + 3 < n && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
                const auto end_c = html.find("-->", i + 4);
                i = (end_c == std::string_view::npos) ? n : (end_c + 3);
                continue;
            }
            const auto gt = html.find('>', i + 1);
            if (gt == std::string_view::npos) break;
            const std::string raw_tag(html.data() + i + 1, gt - i - 1);
            i = gt + 1;
            if (raw_tag.empty()) continue;

            const bool closing = (raw_tag.front() == '/');
            std::size_t name_start = closing ? 1 : 0;
            while (name_start < raw_tag.size() && std::isspace(static_cast<unsigned char>(raw_tag[name_start]))) ++name_start;
            std::size_t name_end = name_start;
            while (name_end < raw_tag.size() && (std::isalnum(static_cast<unsigned char>(raw_tag[name_end])) || raw_tag[name_end] == '-')) ++name_end;
            const std::string tag = to_lower_ascii(raw_tag.substr(name_start, name_end - name_start));

            if (tag == "title") { in_title = !closing; continue; }
            if (is_skip_container(tag)) {
                if (!closing) ++skip_depth;
                else if (skip_depth > 0) --skip_depth;
                continue;
            }
            if (skip_depth > 0) continue;

            if (tag == "pre") {
                flush(true);
                in_pre = !closing;
                cur_kind = in_pre ? RenderedLineKind::Code : RenderedLineKind::Normal;
                prev_space = true;
            } else if (tag == "br") {
                flush(false);
            } else if (tag == "hr") {
                flush(false);
                page.lines.push_back(RenderedLine{RenderedLineKind::Rule, ""});
            } else if (is_heading_tag(tag)) {
                if (!closing) {
                    flush(true);
                    cur_kind = (tag[1] <= '2') ? RenderedLineKind::Heading : RenderedLineKind::SubHeading;
                } else {
                    flush(true);
                    cur_kind = RenderedLineKind::Normal;
                }
            } else if (tag == "blockquote") {
                flush(true);
                if (!closing) { ++quote_depth; cur_kind = RenderedLineKind::Quote; cur = "| "; prev_space = true; }
                else { if (quote_depth > 0) --quote_depth; cur_kind = quote_depth > 0 ? RenderedLineKind::Quote : RenderedLineKind::Normal; }
            } else if (tag == "ol") {
                flush(false);
                in_ol = !closing;
                ol_counter = 0;
            } else if (tag == "ul") {
                flush(false);
                if (closing) in_ol = false;
            } else if (tag == "li") {
                if (!closing) {
                    flush(false);
                    cur_kind = RenderedLineKind::ListItem;
                    if (in_ol) { ++ol_counter; cur = std::to_string(ol_counter) + ". "; }
                    else { cur = "* "; }
                    prev_space = true;
                } else {
                    flush(false);
                    cur_kind = RenderedLineKind::Normal;
                }
            } else if (tag == "tr") {
                flush(false);
                if (!closing) { in_row = true; cur_kind = RenderedLineKind::TableRow; }
                else { in_row = false; cur_kind = RenderedLineKind::Normal; }
            } else if ((tag == "td" || tag == "th") && in_row) {
                if (!closing) {
                    if (!cur.empty()) { cur += " | "; prev_space = true; }
                }
            } else if (tag == "img") {
                const std::string alt = extract_attr(raw_tag.substr(name_end), "alt");
                if (!alt.empty()) {
                    flush(false);
                    page.lines.push_back(RenderedLine{RenderedLineKind::Image, "[img: " + alt + "]"});
                }
            } else if (tag == "video" || tag == "audio") {
                if (!closing) {
                    const std::string src = extract_attr(raw_tag.substr(name_end), "src");
                    const std::string resolved = resolve_url(base_url, src);
                    flush(false);
                    if (!resolved.empty() && page.links.size() < 99) {
                        const int link_num = static_cast<int>(page.links.size()) + 1;
                        const std::string label = "[" + tag + ": " + resolved + "]";
                        page.links.push_back(HtmlLink{link_num, label, resolved});
                        page.lines.push_back(RenderedLine{RenderedLineKind::SubHeading, "[" + std::to_string(link_num) + "] " + label + " (Ctrl+P to play)"});
                    } else {
                        page.lines.push_back(RenderedLine{RenderedLineKind::SubHeading, "[" + tag + " element]"});
                    }
                }
            } else if (tag == "source") {
                const std::string src = extract_attr(raw_tag.substr(name_end), "src");
                const std::string resolved = resolve_url(base_url, src);
                if (!resolved.empty() && page.links.size() < 99) {
                    const int link_num = static_cast<int>(page.links.size()) + 1;
                    const std::string label = "media source: " + resolved;
                    page.links.push_back(HtmlLink{link_num, label, resolved});
                    flush(false);
                    page.lines.push_back(RenderedLine{RenderedLineKind::Image, "[" + std::to_string(link_num) + "] " + label + " (Ctrl+P to play)"});
                }
            } else if (tag == "a") {
                if (!closing) {
                    const std::string href = extract_attr(raw_tag.substr(name_end), "href");
                    const std::string resolved = resolve_url(base_url, href);
                    if (!resolved.empty()) { in_link = true; cur_href = resolved; cur_link_text.clear(); }
                } else if (in_link) {
                    in_link = false;
                    while (!cur_link_text.empty() && cur_link_text.front() == ' ') cur_link_text.erase(cur_link_text.begin());
                    while (!cur_link_text.empty() && cur_link_text.back() == ' ') cur_link_text.pop_back();
                    if (!cur_link_text.empty() && page.links.size() < 99) {
                        const int link_num = static_cast<int>(page.links.size()) + 1;
                        page.links.push_back(HtmlLink{link_num, cur_link_text, cur_href});
                        cur += "[" + std::to_string(link_num) + "]";
                        prev_space = false;
                    }
                    cur_href.clear();
                    cur_link_text.clear();
                }
            } else if (is_block_tag(tag)) {
                flush(tag == "p");
            }
            continue;
        }

        if (html[i] == '&') {
            const auto semi = html.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 10) {
                const std::string ent(html.data() + i + 1, semi - i - 1);
                const std::string decoded = decode_entity(ent);
                if (!decoded.empty()) {
                    for (char c : decoded) push_char(c);
                    i = semi + 1;
                    continue;
                }
            }
        }

        push_char(html[i++]);
    }

    flush(false);
    while (!page.title.empty() && page.title.front() == ' ') page.title.erase(page.title.begin());
    while (!page.title.empty() && page.title.back() == ' ') page.title.pop_back();

    // Rich extraction fallback for JS-heavy sites (YouTube, SPAs)
    const bool is_youtube = (base_url.find("youtube.com") != std::string_view::npos ||
                             base_url.find("youtu.be") != std::string_view::npos);
    if (is_youtube || page.lines.size() < 8) {
        if (page.title.empty()) {
            const std::string og_title = extract_meta_tag(html, "og:title");
            if (!og_title.empty()) page.title = og_title;
        }
        if (is_youtube) {
            extract_youtube_videos(html, page, wrap_width);
        }
        if (page.lines.size() < 4) {
            std::string desc = extract_meta_tag(html, "og:description");
            if (desc.empty()) desc = extract_meta_tag(html, "description");
            if (!desc.empty()) {
                if (!page.title.empty()) {
                    page.lines.push_back(RenderedLine{RenderedLineKind::Heading, page.title});
                    page.lines.push_back(RenderedLine{RenderedLineKind::Rule, ""});
                }
                push_wrapped(page.lines, desc, RenderedLineKind::Normal, wrap_width);
                page.lines.push_back(RenderedLine{RenderedLineKind::Normal, ""});
                push_wrapped(page.lines,
                             "| Note: This site relies heavily on client-side JavaScript. "
                             "Metadata & extracted links are shown above. Press Ctrl+O to open in your default browser.",
                             RenderedLineKind::Quote,
                             wrap_width);
            }
        }
    }
    return page;
}

} // namespace scout
