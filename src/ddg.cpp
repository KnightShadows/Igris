#include "ddg.hpp"
#include "net.hpp"

#include <cctype>
#include <string>

namespace scout {

namespace {

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string strip_tags_and_entities(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool in_tag = false;
    bool prev_space = true;

    auto push_c = [&](char c) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(c);
            prev_space = false;
        }
    };

    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '<') {
            in_tag = true;
            continue;
        }
        if (raw[i] == '>') {
            in_tag = false;
            continue;
        }
        if (in_tag) continue;

        if (raw[i] == '&') {
            const auto semi = raw.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 10) {
                const std::string ent(raw.data() + i + 1, semi - i - 1);
                if (ent == "amp") { push_c('&'); i = semi; continue; }
                if (ent == "lt") { push_c('<'); i = semi; continue; }
                if (ent == "gt") { push_c('>'); i = semi; continue; }
                if (ent == "quot") { push_c('"'); i = semi; continue; }
                if (ent == "apos" || ent == "#39" || ent == "#x27") { push_c('\''); i = semi; continue; }
                if (ent == "nbsp") { push_c(' '); i = semi; continue; }
                if (ent == "hellip") { push_c('.'); push_c('.'); push_c('.'); i = semi; continue; }
                if (ent == "mdash" || ent == "ndash") { push_c('-'); i = semi; continue; }
            }
        }
        push_c(raw[i]);
    }

    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string find_href_attr(std::string_view tag_sv) {
    const auto pos = tag_sv.find("href=");
    if (pos == std::string_view::npos) return "";
    std::size_t i = pos + 5;
    if (i >= tag_sv.size()) return "";
    const char q = tag_sv[i];
    if (q == '"' || q == '\'') {
        ++i;
        const auto end = tag_sv.find(q, i);
        if (end == std::string_view::npos) return "";
        return std::string(tag_sv.substr(i, end - i));
    }
    std::size_t end = i;
    while (end < tag_sv.size() && !std::isspace(static_cast<unsigned char>(tag_sv[end])) && tag_sv[end] != '>') {
        ++end;
    }
    return std::string(tag_sv.substr(i, end - i));
}

} // namespace

std::string url_encode(std::string_view input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 2);
    for (unsigned char c : input) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string url_decode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '+') {
            out.push_back(' ');
        } else if (input[i] == '%' && i + 2 < input.size()) {
            const int hi = hex_val(input[i + 1]);
            const int lo = hex_val(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(input[i]);
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

std::string unwrap_ddg_url(std::string_view href) {
    std::string s(href);
    // Decode HTML &amp; in query string if present
    std::size_t amp = 0;
    while ((amp = s.find("&amp;", amp)) != std::string::npos) {
        s.replace(amp, 5, "&");
        ++amp;
    }

    const auto uddg_pos = s.find("uddg=");
    if (uddg_pos != std::string::npos) {
        const std::size_t start = uddg_pos + 5;
        const auto end = s.find('&', start);
        const std::string_view encoded = (end == std::string::npos)
                                             ? std::string_view(s).substr(start)
                                             : std::string_view(s).substr(start, end - start);
        std::string decoded = url_decode(encoded);
        if (!decoded.empty()) return decoded;
    }

    if (s.size() >= 2 && s[0] == '/' && s[1] == '/') {
        return "https:" + s;
    }
    if (!s.empty() && s.front() == '/') {
        return "https://duckduckgo.com" + s;
    }
    return s;
}

std::vector<WebSearchResult> parse_ddg_html(std::string_view html) {
    std::vector<WebSearchResult> results;
    std::size_t pos = 0;

    while (pos < html.size() && results.size() < 25) {
        const auto marker = html.find("result__a", pos);
        if (marker == std::string_view::npos) break;

        // Walk back to '<a '
        const auto tag_open = html.rfind("<a", marker);
        if (tag_open == std::string_view::npos) {
            pos = marker + 9;
            continue;
        }
        const auto tag_close = html.find('>', marker);
        if (tag_close == std::string_view::npos) break;

        const std::string open_tag(html.data() + tag_open, tag_close - tag_open + 1);
        const std::string raw_href = find_href_attr(open_tag);

        const auto a_end = html.find("</a>", tag_close + 1);
        if (a_end == std::string_view::npos) break;

        const std::string title = strip_tags_and_entities(html.substr(tag_close + 1, a_end - tag_close - 1));
        const std::string url = unwrap_ddg_url(raw_href);

        // Look ahead for result__snippet before the next result__a
        const auto next_res = html.find("result__a", a_end);
        const std::size_t search_limit = (next_res == std::string_view::npos) ? html.size() : next_res;
        std::string snippet;
        const auto snip_marker = html.find("result__snippet", a_end);
        if (snip_marker != std::string_view::npos && snip_marker < search_limit) {
            const auto snip_gt = html.find('>', snip_marker);
            if (snip_gt != std::string_view::npos && snip_gt < search_limit) {
                auto snip_end = html.find("</a>", snip_gt + 1);
                if (snip_end == std::string_view::npos || snip_end > search_limit) {
                    snip_end = html.find("</div>", snip_gt + 1);
                }
                if (snip_end != std::string_view::npos && snip_end <= search_limit) {
                    snippet = strip_tags_and_entities(html.substr(snip_gt + 1, snip_end - snip_gt - 1));
                }
            }
        }

        if (!title.empty() && !url.empty() && url.find("duckduckgo.com/y.js") == std::string::npos) {
            results.push_back(WebSearchResult{title, url, snippet});
        }
        pos = a_end + 4;
    }

    return results;
}

std::string json_unescape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (std::size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '\\' && i + 1 < sv.size()) {
            const char next = sv[++i];
            if (next == '"') out.push_back('"');
            else if (next == '\\') out.push_back('\\');
            else if (next == '/') out.push_back('/');
            else if (next == 'n') out.push_back(' ');
            else if (next == 'r') {}
            else if (next == 't') out.push_back(' ');
            else out.push_back(next);
        } else {
            out.push_back(sv[i]);
        }
    }
    return out;
}

std::string json_extract_string(std::string_view obj, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\":\"";
    const auto pos = obj.find(needle);
    if (pos == std::string_view::npos) return "";
    std::size_t i = pos + needle.size();
    std::string raw;
    while (i < obj.size()) {
        if (obj[i] == '\\' && i + 1 < obj.size()) {
            raw.push_back(obj[i]);
            raw.push_back(obj[i + 1]);
            i += 2;
            continue;
        }
        if (obj[i] == '"') break;
        raw.push_back(obj[i++]);
    }
    return json_unescape(raw);
}

std::vector<WebSearchResult> parse_ddg_instant_json(std::string_view json) {
    std::vector<WebSearchResult> results;
    const std::string heading = json_extract_string(json, "Heading");
    const std::string abstract_text = json_extract_string(json, "AbstractText");
    const std::string abstract_url = json_extract_string(json, "AbstractURL");
    if (!abstract_text.empty() && !abstract_url.empty()) {
        results.push_back(WebSearchResult{
            heading.empty() ? abstract_url : heading,
            abstract_url,
            abstract_text
        });
    }

    // Parse RelatedTopics entries containing FirstURL + Text
    std::size_t pos = 0;
    while (pos < json.size() && results.size() < 20) {
        const auto url_key = json.find("\"FirstURL\":\"", pos);
        if (url_key == std::string_view::npos) break;
        const std::size_t u_start = url_key + 12;
        std::size_t u_end = u_start;
        while (u_end < json.size()) {
            if (json[u_end] == '\\' && u_end + 1 < json.size()) { u_end += 2; continue; }
            if (json[u_end] == '"') break;
            ++u_end;
        }
        const std::string url = json_unescape(std::string(json.data() + u_start, u_end - u_start));

        const auto text_key = json.find("\"Text\":\"", u_end);
        const auto next_url = json.find("\"FirstURL\":\"", u_end);
        if (text_key != std::string_view::npos && (next_url == std::string_view::npos || text_key < next_url)) {
            const std::size_t t_start = text_key + 8;
            std::size_t t_end = t_start;
            while (t_end < json.size()) {
                if (json[t_end] == '\\' && t_end + 1 < json.size()) { t_end += 2; continue; }
                if (json[t_end] == '"') break;
                ++t_end;
            }
            const std::string text = json_unescape(std::string(json.data() + t_start, t_end - t_start));
            if (!url.empty() && !text.empty()) {
                // Use first clause as title if concise
                std::string title = text;
                const auto sep = text.find(" - ");
                if (sep != std::string::npos && sep > 2 && sep < 72) {
                    title = text.substr(0, sep);
                } else if (title.size() > 72) {
                    title = title.substr(0, 69) + "...";
                }
                results.push_back(WebSearchResult{title, url, text});
            }
            pos = t_end + 1;
        } else {
            pos = u_end + 1;
        }
    }

    return results;
}

WebSearchResponse search_duckduckgo(std::string_view query, int timeout_ms) {
    WebSearchResponse out;
    out.query = std::string(query);
    if (query.empty()) return out;

    const std::string enc = url_encode(query);

    // 1. Try DuckDuckGo HTML index for full web search results.
    const HttpResponse html_resp = http_get("https://html.duckduckgo.com/html/?q=" + enc, timeout_ms);
    out.status_code = html_resp.status_code;
    out.elapsed_ms = html_resp.elapsed_ms;
    if (html_resp.error.empty() && html_resp.status_code == 200) {
        out.results = parse_ddg_html(html_resp.body);
        if (!out.results.empty()) return out;
    }

    // 2. Fallback to DuckDuckGo's official Instant Answer JSON API.
    const HttpResponse api_resp = http_get(
        "https://api.duckduckgo.com/?q=" + enc + "&format=json&no_html=1&skip_disambig=1",
        timeout_ms);
    out.elapsed_ms += api_resp.elapsed_ms;
    if (api_resp.error.empty() && api_resp.status_code == 200) {
        out.status_code = 200;
        out.results = parse_ddg_instant_json(api_resp.body);
        if (!out.results.empty()) return out;
    }

    if (!html_resp.error.empty()) {
        out.error = html_resp.error;
    } else if (html_resp.status_code != 200) {
        out.error = "DuckDuckGo returned HTTP " + std::to_string(html_resp.status_code) +
                    " (rate limited or no Instant Answer). Try Tab -> LOCAL.";
    }
    return out;
}

} // namespace scout
