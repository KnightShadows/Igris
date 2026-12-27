#include "browser_engine.hpp"
#include "net.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace scout {

namespace {

constexpr const char* kBookmarksFile = ".igris_bookmarks.txt";
constexpr const char* kHistoryFile   = ".igris_history.txt";
constexpr const char* kCookiesFile   = ".igris_cookies.txt";
constexpr const char* kDownloadsFile = ".igris_downloads.txt";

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
    if (std::ifstream in(kBookmarksFile); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto tab = line.find('\t');
            if (tab != std::string::npos && tab + 1 < line.size()) {
                bookmarks_.push_back(BookmarkItem{line.substr(0, tab), line.substr(tab + 1)});
            }
        }
    }

    history_.clear();
    if (std::ifstream in(kHistoryFile); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto t1 = line.find('\t');
            const auto t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos && t2 + 1 < line.size()) {
                history_.push_back(HistoryItem{line.substr(t1 + 1, t2 - t1 - 1), line.substr(t2 + 1), line[0] == 'U'});
            }
        }
    }

    cookies_.clear();
    if (std::ifstream in(kCookiesFile); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto t1 = line.find('\t');
            const auto t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos) {
                cookies_.push_back(CookieEntry{line.substr(0, t1), line.substr(t1 + 1, t2 - t1 - 1), line.substr(t2 + 1)});
            }
        }
    }

    downloads_.clear();
    if (std::ifstream in(kDownloadsFile); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto t1 = line.find('\t');
            const auto t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos) {
                std::size_t sz = 0;
                try { sz = static_cast<std::size_t>(std::stoull(line.substr(t2 + 1))); } catch (...) {}
                downloads_.push_back(DownloadItem{line.substr(0, t1), line.substr(t1 + 1, t2 - t1 - 1), sz});
            }
        }
    }
}

void BrowserEngine::save_bookmarks() const {
    std::ofstream out(kBookmarksFile, std::ios::trunc);
    if (!out) return;
    for (const auto& b : bookmarks_) out << b.title << '\t' << b.url << '\n';
}

void BrowserEngine::save_history() const {
    std::ofstream out(kHistoryFile, std::ios::trunc);
    if (!out) return;
    for (const auto& h : history_) out << (h.is_url ? 'U' : 'Q') << '\t' << h.title << '\t' << h.target << '\n';
}

void BrowserEngine::save_cookies() const {
    std::ofstream out(kCookiesFile, std::ios::trunc);
    if (!out) return;
    for (const auto& c : cookies_) out << c.host << '\t' << c.name << '\t' << c.value << '\n';
}

void BrowserEngine::save_downloads() const {
    std::ofstream out(kDownloadsFile, std::ios::trunc);
    if (!out) return;
    for (const auto& d : downloads_) out << d.filename << '\t' << d.url << '\t' << d.bytes << '\n';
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
    }
    save_cookies();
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
    res.url = normalize_url(raw_url);

    if (!incognito && !force_fresh) {
        auto it = page_cache_.find(res.url);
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
        return res;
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
        }

        if (!incognito) {
            page_cache_[res.url] = res;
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
            save_bookmarks();
            return false;
        }
    }
    bookmarks_.push_back(BookmarkItem{title.empty() ? url : title, url});
    save_bookmarks();
    return true;
}

void BrowserEngine::record_history(const std::string& title, const std::string& target, bool is_url) {
    if (target.empty()) return;
    if (!history_.empty() && history_.front().target == target) return;
    history_.insert(history_.begin(), HistoryItem{title, target, is_url});
    if (history_.size() > 200) history_.resize(200);
    save_history();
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
    save_downloads();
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
