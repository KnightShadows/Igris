#pragma once

#include "ddg.hpp"
#include "html.hpp"
#include "storage.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace scout {

struct CookieEntry {
    std::string host;
    std::string name;
    std::string value;
};

struct BookmarkItem {
    std::string title;
    std::string url;
};

struct HistoryItem {
    std::string title;
    std::string target;
    bool is_url = true;
};

struct DownloadItem {
    std::string filename;
    std::string url;
    std::size_t bytes = 0;
};

struct NavigateResult {
    std::string url;
    int status_code = 0;
    std::size_t bytes = 0;
    double elapsed_ms = 0.0;
    bool from_cache = false;
    bool blocked = false;
    std::string content_type;
    std::string error;
    ParsedPage page;
};

// Headless browser engine designed to power both the TUI and the future MCP server.
class BrowserEngine {
public:
    BrowserEngine();

    void load_state();
    void save_bookmarks() const;
    void save_history() const;
    void save_cookies() const;
    void save_downloads() const;

    // Cookie jar operations
    void store_set_cookies(const std::string& url, const std::vector<std::string>& set_cookie_headers);
    std::string build_cookie_header(const std::string& url) const;
    const std::vector<CookieEntry>& cookies() const { return cookies_; }

    // Core navigation & search (MCP-friendly)
    NavigateResult navigate(const std::string& raw_url,
                            int wrap_width = 88,
                            bool force_fresh = false,
                            bool incognito = false);
    WebSearchResponse search_web(const std::string& query,
                                 bool force_fresh = false,
                                 bool incognito = false);

    // Bookmarks, history, downloads
    bool is_bookmarked(const std::string& url) const;
    bool toggle_bookmark(const std::string& title, const std::string& url);
    void record_history(const std::string& title, const std::string& target, bool is_url);
    DownloadItem save_page(const std::string& title, const std::string& url, const ParsedPage& page);

    const std::vector<BookmarkItem>& bookmarks() const { return bookmarks_; }
    const std::vector<HistoryItem>& history() const { return history_; }
    const std::vector<DownloadItem>& downloads() const { return downloads_; }
    std::size_t blocked_count() const { return blocked_count_; }
    std::size_t cached_pages() const { return page_cache_.size(); }

    // Minimal JSON string escaper for MCP JSON-RPC output
    static std::string json_escape(const std::string& s);

private:
    std::vector<CookieEntry> cookies_;
    std::vector<BookmarkItem> bookmarks_;
    std::vector<HistoryItem> history_;
    std::vector<DownloadItem> downloads_;
    std::unordered_map<std::string, NavigateResult> page_cache_;
    std::unordered_map<std::string, WebSearchResponse> search_cache_;
    igris::storage::BrowserStore store_{"igris.db"};
    std::size_t blocked_count_ = 0;
};

} // namespace scout
