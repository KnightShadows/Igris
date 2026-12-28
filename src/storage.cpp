#include "storage.hpp"

#include <sqlite3.h>
#include <utility>

namespace igris::storage {

namespace {

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) sqlite3_finalize(stmt);
    }
};

std::string col_text(sqlite3_stmt* stmt, int col) {
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    return txt ? reinterpret_cast<const char*>(txt) : "";
}

} // namespace

BrowserStore::BrowserStore(const std::string& db_path) {
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        if (db_) {
            last_error_ = sqlite3_errmsg(db_);
            sqlite3_close(db_);
            db_ = nullptr;
        } else {
            last_error_ = "Failed to allocate sqlite3 handle";
        }
        return;
    }
    init_schema();
}

BrowserStore::~BrowserStore() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

BrowserStore::BrowserStore(BrowserStore&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)),
      last_error_(std::move(other.last_error_)) {}

BrowserStore& BrowserStore::operator=(BrowserStore&& other) noexcept {
    if (this != &other) {
        if (db_) sqlite3_close(db_);
        db_ = std::exchange(other.db_, nullptr);
        last_error_ = std::move(other.last_error_);
    }
    return *this;
}

bool BrowserStore::exec(const char* sql) {
    if (!db_) return false;
    char* errmsg = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK) {
        if (errmsg) {
            last_error_ = errmsg;
            sqlite3_free(errmsg);
        } else {
            last_error_ = sqlite3_errmsg(db_);
        }
        return false;
    }
    return true;
}

void BrowserStore::init_schema() {
    // High-throughput, low-latency SQLite settings (WAL avoids full fsync per write).
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    exec("PRAGMA busy_timeout=3000;");
    exec("PRAGMA temp_store=MEMORY;");

    exec("CREATE TABLE IF NOT EXISTS bookmarks ("
         "  url TEXT PRIMARY KEY,"
         "  title TEXT NOT NULL,"
         "  created_at INTEGER DEFAULT (strftime('%s','now'))"
         ");");
    exec("CREATE TABLE IF NOT EXISTS history ("
         "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
         "  title TEXT NOT NULL,"
         "  target TEXT NOT NULL,"
         "  is_url INTEGER NOT NULL,"
         "  visited_at INTEGER DEFAULT (strftime('%s','now'))"
         ");");
    exec("CREATE TABLE IF NOT EXISTS cookies ("
         "  host TEXT NOT NULL,"
         "  name TEXT NOT NULL,"
         "  value TEXT NOT NULL,"
         "  PRIMARY KEY (host, name)"
         ");");
    exec("CREATE TABLE IF NOT EXISTS downloads ("
         "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
         "  filename TEXT NOT NULL,"
         "  url TEXT NOT NULL,"
         "  bytes INTEGER NOT NULL,"
         "  saved_at INTEGER DEFAULT (strftime('%s','now'))"
         ");");
}

bool BrowserStore::upsert_bookmark(const std::string& title, const std::string& url) {
    if (!db_ || url.empty()) return false;
    StmtGuard g;
    const char* sql = "INSERT INTO bookmarks (url, title) VALUES (?1, ?2) "
                      "ON CONFLICT(url) DO UPDATE SET title = excluded.title;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, title.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool BrowserStore::remove_bookmark(const std::string& url) {
    if (!db_ || url.empty()) return false;
    StmtGuard g;
    const char* sql = "DELETE FROM bookmarks WHERE url = ?1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, url.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<StoredBookmark> BrowserStore::list_bookmarks() const {
    std::vector<StoredBookmark> out;
    if (!db_) return out;
    StmtGuard g;
    const char* sql = "SELECT title, url FROM bookmarks ORDER BY created_at DESC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.push_back(StoredBookmark{col_text(g.stmt, 0), col_text(g.stmt, 1)});
    }
    return out;
}

bool BrowserStore::add_history(const std::string& title, const std::string& target, bool is_url) {
    if (!db_ || target.empty()) return false;
    StmtGuard g;
    const char* sql = "INSERT INTO history (title, target, is_url) VALUES (?1, ?2, ?3);";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, target.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(g.stmt, 3, is_url ? 1 : 0);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<StoredHistory> BrowserStore::list_history(std::size_t limit) const {
    std::vector<StoredHistory> out;
    if (!db_) return out;
    StmtGuard g;
    const char* sql = "SELECT title, target, is_url FROM history ORDER BY id DESC LIMIT ?1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(g.stmt, 1, static_cast<sqlite3_int64>(limit));
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.push_back(StoredHistory{col_text(g.stmt, 0), col_text(g.stmt, 1), sqlite3_column_int(g.stmt, 2) != 0});
    }
    return out;
}

bool BrowserStore::upsert_cookie(const std::string& host, const std::string& name, const std::string& value) {
    if (!db_ || host.empty() || name.empty()) return false;
    StmtGuard g;
    const char* sql = "INSERT INTO cookies (host, name, value) VALUES (?1, ?2, ?3) "
                      "ON CONFLICT(host, name) DO UPDATE SET value = excluded.value;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, host.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 3, value.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<StoredCookie> BrowserStore::list_cookies() const {
    std::vector<StoredCookie> out;
    if (!db_) return out;
    StmtGuard g;
    const char* sql = "SELECT host, name, value FROM cookies ORDER BY host, name;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.push_back(StoredCookie{col_text(g.stmt, 0), col_text(g.stmt, 1), col_text(g.stmt, 2)});
    }
    return out;
}

bool BrowserStore::add_download(const std::string& filename, const std::string& url, std::size_t bytes) {
    if (!db_ || filename.empty()) return false;
    StmtGuard g;
    const char* sql = "INSERT INTO downloads (filename, url, bytes) VALUES (?1, ?2, ?3);";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, filename.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, url.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(g.stmt, 3, static_cast<sqlite3_int64>(bytes));
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<StoredDownload> BrowserStore::list_downloads(std::size_t limit) const {
    std::vector<StoredDownload> out;
    if (!db_) return out;
    StmtGuard g;
    const char* sql = "SELECT filename, url, bytes FROM downloads ORDER BY id DESC LIMIT ?1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(g.stmt, 1, static_cast<sqlite3_int64>(limit));
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.push_back(StoredDownload{
            col_text(g.stmt, 0),
            col_text(g.stmt, 1),
            static_cast<std::size_t>(sqlite3_column_int64(g.stmt, 2))
        });
    }
    return out;
}

} // namespace igris::storage
