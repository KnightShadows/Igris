#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct sqlite3;

namespace igris::storage {

struct StoredBookmark {
    std::string title;
    std::string url;
};

struct StoredHistory {
    std::string title;
    std::string target;
    bool is_url = true;
};

struct StoredCookie {
    std::string host;
    std::string name;
    std::string value;
};

struct StoredDownload {
    std::string filename;
    std::string url;
    std::size_t bytes = 0;
};

// RAII SQLite3 storage backend for Igris Browser (bookmarks, history, cookies, downloads).
class BrowserStore {
public:
    explicit BrowserStore(const std::string& db_path = "igris.db");
    ~BrowserStore();

    BrowserStore(const BrowserStore&) = delete;
    BrowserStore& operator=(const BrowserStore&) = delete;
    BrowserStore(BrowserStore&& other) noexcept;
    BrowserStore& operator=(BrowserStore&& other) noexcept;

    bool is_open() const { return db_ != nullptr; }
    std::string last_error() const { return last_error_; }

    // Bookmarks
    bool upsert_bookmark(const std::string& title, const std::string& url);
    bool remove_bookmark(const std::string& url);
    std::vector<StoredBookmark> list_bookmarks() const;

    // History
    bool add_history(const std::string& title, const std::string& target, bool is_url);
    std::vector<StoredHistory> list_history(std::size_t limit = 200) const;

    // Cookies
    bool upsert_cookie(const std::string& host, const std::string& name, const std::string& value);
    std::vector<StoredCookie> list_cookies() const;

    // Downloads
    bool add_download(const std::string& filename, const std::string& url, std::size_t bytes);
    std::vector<StoredDownload> list_downloads(std::size_t limit = 100) const;

private:
    bool exec(const char* sql);
    void init_schema();

    sqlite3* db_ = nullptr;
    std::string last_error_;
};

} // namespace igris::storage
