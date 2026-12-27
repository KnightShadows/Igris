#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace scout {

struct WebSearchResult {
    std::string title;
    std::string url;
    std::string snippet;
};

struct WebSearchResponse {
    std::string query;
    std::vector<WebSearchResult> results;
    double elapsed_ms = 0.0;
    int status_code = 0;
    std::string error;

    bool ok() const { return error.empty(); }
};

std::string url_encode(std::string_view input);
std::string url_decode(std::string_view input);

// Extract real destination URL from a DuckDuckGo redirect link (/l/?uddg=...).
std::string unwrap_ddg_url(std::string_view href);

// Parse DuckDuckGo's lightweight HTML search results page (html.duckduckgo.com).
std::vector<WebSearchResult> parse_ddg_html(std::string_view html);

// Perform a live web search against DuckDuckGo HTML index.
WebSearchResponse search_duckduckgo(std::string_view query, int timeout_ms = 10000);

} // namespace scout
