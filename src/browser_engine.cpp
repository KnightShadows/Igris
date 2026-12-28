#include "browser_engine.hpp"
#include "headless.hpp"
#include "net.hpp"

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

namespace scout {

namespace {

std::shared_ptr<spdlog::logger> engine_logger() {
    static std::shared_ptr<spdlog::logger> logger = []() -> std::shared_ptr<spdlog::logger> {
        try {
            auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(".igris.log", false);
            auto l = std::make_shared<spdlog::logger>("igris", sink);
            l->set_level(spdlog::level::info);
            l->flush_on(spdlog::level::warn);
            return l;
        } catch (...) {
            return nullptr;
        }
    }();
    return logger;
}

std::string sanitize_name(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') out.push_back(c);
        else if (c == ' ' || c == '/' || c == '\\' || c == '.') out.push_back('_');
    }
    if (out.empty()) out = "page";
    if (out.size() > 60) out.resize(60);
    return out;
}

} // namespace

BrowserEngine::BrowserEngine() = default;

void BrowserEngine::load_state() {
    bookmarks_.clear();
    history_.clear();
    cookies_.clear();
    downloads_.clear();

    if (store_.is_open()) {
        for (const auto& b : store_.list_bookmarks()) {
            bookmarks_.push_back(BookmarkItem{b.title, b.url});
        }
        for (const auto& h : store_.list_history(200)) {
            history_.push_back(HistoryItem{h.title, h.target, h.is_url});
        }
        for (const auto& c : store_.list_cookies()) {
            cookies_.push_back(CookieEntry{c.host, c.name, c.value});
        }
        for (const auto& d : store_.list_downloads(100)) {
            downloads_.push_back(DownloadItem{d.filename, d.url, d.bytes});
        }
        if (auto log = engine_logger()) {
            log->info("Loaded state from igris.db (bookmarks={}, history={}, cookies={}, downloads={})",
                      bookmarks_.size(), history_.size(), cookies_.size(), downloads_.size());
        }
    }
}

void BrowserEngine::save_bookmarks() const {
    if (!store_.is_open()) return;
    for (const auto& b : bookmarks_) {
        const_cast<igris::storage::BrowserStore&>(store_).upsert_bookmark(b.title, b.url);
    }
}

void BrowserEngine::save_history() const {
    // Written incrementally in record_history().
}

void BrowserEngine::save_cookies() const {
    if (!store_.is_open()) return;
    for (const auto& c : cookies_) {
        const_cast<igris::storage::BrowserStore&>(store_).upsert_cookie(c.host, c.name, c.value);
    }
}

void BrowserEngine::save_downloads() const {
    // Written incrementally in save_page().
}

void BrowserEngine::store_set_cookies(const std::string& url, const std::vector<std::string>& set_cookie_headers) {
    const std::string host = extract_host(url);
    if (host.empty()) return;
    for (const auto& hdr : set_cookie_headers) {
        const auto semi = hdr.find(';');
        const std::string pair = (semi == std::string::npos) ? hdr : hdr.substr(0, semi);
        const auto eq = pair.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string name = pair.substr(0, eq);
        std::string val = pair.substr(eq + 1);
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(name.begin());
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
        if (name.empty()) continue;

        bool updated = false;
        for (auto& c : cookies_) {
            if (c.host == host && c.name == name) {
                c.value = val;
                updated = true;
                break;
            }
        }
        if (!updated && cookies_.size() < 512) {
            cookies_.push_back(CookieEntry{host, name, val});
        }
        if (store_.is_open()) {
            store_.upsert_cookie(host, name, val);
        }
    }
}

std::string BrowserEngine::build_cookie_header(const std::string& url) const {
    const std::string host = extract_host(url);
    if (host.empty()) return "";
    std::string hdr;
    for (const auto& c : cookies_) {
        if (host == c.host ||
            (host.size() > c.host.size() &&
             host.compare(host.size() - c.host.size(), c.host.size(), c.host) == 0 &&
             host[host.size() - c.host.size() - 1] == '.')) {
            if (!hdr.empty()) hdr += "; ";
            hdr += c.name + "=" + c.value;
        }
    }
    return hdr;
}

NavigateResult BrowserEngine::navigate(const std::string& raw_url,
                                       int wrap_width,
                                       bool force_fresh,
                                       bool incognito) {
    NavigateResult res;
    const std::string requested_url = normalize_url(raw_url);
    res.url = requested_url;

    if (!incognito && !force_fresh) {
        auto it = page_cache_.find(requested_url);
        if (it != page_cache_.end()) {
            NavigateResult cached = it->second;
            cached.from_cache = true;
            cached.elapsed_ms = 0.02;
            return cached;
        }
    }

    HttpRequestOptions opts;
    opts.method = "GET";
    opts.apply_adblock = true;
    if (!incognito) opts.cookie_header = build_cookie_header(res.url);

    const HttpResponse http = http_request(res.url, opts);
    res.url = http.final_url.empty() ? res.url : http.final_url;
    res.status_code = http.status_code;
    res.bytes = http.body.size();
    res.elapsed_ms = http.elapsed_ms;
    res.content_type = http.content_type;
    res.error = http.error;
    res.blocked = http.blocked;
    if (http.blocked) {
        ++blocked_count_;
        if (auto log = engine_logger()) log->info("Blocked ad/tracker URL: {}", res.url);
        return res;
    }
    if (auto log = engine_logger()) {
        if (!http.error.empty()) log->warn("Navigate failed {} : {}", res.url, http.error);
        else log->info("Navigate {} -> HTTP {} ({} bytes, {:.1f} ms)", res.url, res.status_code, res.bytes, res.elapsed_ms);
    }

    if (http.error.empty()) {
        if (!incognito && !http.set_cookies.empty()) {
            store_set_cookies(res.url, http.set_cookies);
        }
        if (http.content_type.find("text/plain") != std::string::npos ||
            http.content_type.find("application/json") != std::string::npos) {
            res.page.title = res.url;
            std::istringstream iss(http.body);
            std::string line;
            while (std::getline(iss, line) && res.page.lines.size() < 600) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                res.page.lines.push_back(RenderedLine{RenderedLineKind::Normal, line});
            }
        } else {
            res.page = parse_html(http.body, res.url, wrap_width);
            if (looks_like_js_spa(http.body, res.page.lines.size())) {
                const HeadlessResult hr = fetch_with_headless(res.url, 18000);
                if (hr.ok && !hr.html.empty()) {
                    ParsedPage js_page = parse_html(hr.html, res.url, wrap_width);
                    if (js_page.lines.size() >= res.page.lines.size()) {
                        res.page = std::move(js_page);
                        res.bytes = hr.html.size();
                        res.elapsed_ms += hr.elapsed_ms;
                        if (auto log = engine_logger()) {
                            log->info("JS SPA upgraded via headless engine {} ({:.1f} ms)",
                                      hr.engine_path, hr.elapsed_ms);
                        }
                    }
                }
            }
        }

        if (!incognito) {
            if (page_cache_.size() >= 64) page_cache_.clear();
            page_cache_[res.url] = res;
            if (requested_url != res.url) {
                page_cache_[requested_url] = res;
            }
            record_history(res.page.title.empty() ? res.url : res.page.title, res.url, true);
        }
    }
    return res;
}

WebSearchResponse BrowserEngine::search_web(const std::string& query, bool force_fresh, bool incognito) {
    if (!incognito && !force_fresh) {
        auto it = search_cache_.find(query);
        if (it != search_cache_.end()) {
            WebSearchResponse cached = it->second;
            cached.elapsed_ms = 0.02;
            return cached;
        }
    }
    const WebSearchResponse resp = search_duckduckgo(query);
    if (!incognito && resp.error.empty() && !resp.results.empty()) {
        if (search_cache_.size() >= 64) search_cache_.clear();
        search_cache_[query] = resp;
        record_history("Search: " + query, query, false);
    }
    return resp;
}

bool BrowserEngine::is_bookmarked(const std::string& url) const {
    for (const auto& b : bookmarks_) {
        if (b.url == url) return true;
    }
    return false;
}

bool BrowserEngine::toggle_bookmark(const std::string& title, const std::string& url) {
    for (auto it = bookmarks_.begin(); it != bookmarks_.end(); ++it) {
        if (it->url == url) {
            bookmarks_.erase(it);
            if (store_.is_open()) store_.remove_bookmark(url);
            return false;
        }
    }
    const std::string t = title.empty() ? url : title;
    bookmarks_.push_back(BookmarkItem{t, url});
    if (store_.is_open()) store_.upsert_bookmark(t, url);
    return true;
}

void BrowserEngine::record_history(const std::string& title, const std::string& target, bool is_url) {
    if (target.empty()) return;
    if (!history_.empty() && history_.front().target == target) return;
    history_.insert(history_.begin(), HistoryItem{title, target, is_url});
    if (history_.size() > 200) history_.resize(200);
    if (store_.is_open()) store_.add_history(title, target, is_url);
}

DownloadItem BrowserEngine::save_page(const std::string& title, const std::string& url, const ParsedPage& page) {
    std::filesystem::create_directories("downloads");
    const std::string file = "downloads/" + sanitize_name(title.empty() ? url : title) + ".txt";
    std::ofstream out(file, std::ios::trunc);
    std::size_t bytes = 0;
    if (out) {
        out << title << "\n" << url << "\n\n";
        bytes += title.size() + url.size() + 4;
        for (const auto& rl : page.lines) {
            out << rl.text << "\n";
            bytes += rl.text.size() + 1;
        }
    }
    DownloadItem item{file, url, bytes};
    downloads_.insert(downloads_.begin(), item);
    if (downloads_.size() > 100) downloads_.resize(100);
    if (store_.is_open()) store_.add_download(item.filename, item.url, item.bytes);
    return item;
}

std::string BrowserEngine::json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\b') out += "\\b";
        else if (c == '\f') out += "\\f";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) out += ' ';
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

} // namespace scout
