#include "db.hpp"

#include <sqlite3.h>
#include <cstdlib>
#include <filesystem>
#include <utility>

namespace igris::pm {

namespace {

constexpr int kSchemaVersion = 1;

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

std::string default_pm_db_path() {
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) {
        const std::filesystem::path dir = std::filesystem::path(up) / ".igris";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / "igris_pm.db").string();
    }
#else
    if (const char* home = std::getenv("HOME")) {
        const std::filesystem::path dir = std::filesystem::path(home) / ".igris";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return (dir / "igris_pm.db").string();
    }
#endif
    return "igris_pm.db";
}

PackageDB::PackageDB(const std::string& path) : path_(path) {
    if (path != ":memory:") {
        const auto parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
        }
    }
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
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

PackageDB::~PackageDB() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

PackageDB::PackageDB(PackageDB&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)),
      path_(std::move(other.path_)),
      last_error_(std::move(other.last_error_)) {}

PackageDB& PackageDB::operator=(PackageDB&& other) noexcept {
    if (this != &other) {
        if (db_) sqlite3_close(db_);
        db_ = std::exchange(other.db_, nullptr);
        path_ = std::move(other.path_);
        last_error_ = std::move(other.last_error_);
    }
    return *this;
}

bool PackageDB::exec(const char* sql) {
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

void PackageDB::init_schema() {
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    exec("PRAGMA foreign_keys=ON;");
    exec("PRAGMA busy_timeout=3000;");

    exec("CREATE TABLE IF NOT EXISTS schema_version ("
         "  version INTEGER PRIMARY KEY,"
         "  applied_at TEXT DEFAULT (datetime('now'))"
         ");");

    exec("CREATE TABLE IF NOT EXISTS packages ("
         "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
         "  name TEXT NOT NULL,"
         "  winget_id TEXT UNIQUE NOT NULL,"
         "  installed_version TEXT NOT NULL DEFAULT '',"
         "  available_version TEXT NOT NULL DEFAULT '',"
         "  source TEXT NOT NULL DEFAULT 'winget',"
         "  install_date TEXT DEFAULT (datetime('now')),"
         "  install_location TEXT NOT NULL DEFAULT '',"
         "  install_method TEXT NOT NULL DEFAULT 'winget',"
         "  status TEXT NOT NULL DEFAULT 'installed'"
         ");");

    exec("CREATE TABLE IF NOT EXISTS dependencies ("
         "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
         "  name TEXT UNIQUE NOT NULL,"
         "  version TEXT NOT NULL DEFAULT '',"
         "  arch TEXT NOT NULL DEFAULT 'x64',"
         "  location TEXT NOT NULL DEFAULT '',"
         "  source TEXT NOT NULL DEFAULT 'system',"
         "  ownership TEXT NOT NULL DEFAULT 'pre-existing',"
         "  detection_info TEXT NOT NULL DEFAULT ''"
         ");");

    exec("CREATE TABLE IF NOT EXISTS package_dependencies ("
         "  package_id INTEGER NOT NULL,"
         "  dependency_id INTEGER NOT NULL,"
         "  required_version TEXT NOT NULL DEFAULT '*',"
         "  compatibility TEXT NOT NULL DEFAULT 'compatible',"
         "  relationship_type TEXT NOT NULL DEFAULT 'runtime',"
         "  PRIMARY KEY (package_id, dependency_id),"
         "  FOREIGN KEY (package_id) REFERENCES packages(id) ON DELETE CASCADE,"
         "  FOREIGN KEY (dependency_id) REFERENCES dependencies(id) ON DELETE CASCADE"
         ");");

    exec("CREATE TABLE IF NOT EXISTS history ("
         "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
         "  package_key TEXT NOT NULL,"
         "  operation TEXT NOT NULL,"
         "  started_at TEXT DEFAULT (datetime('now')),"
         "  finished_at TEXT DEFAULT (datetime('now')),"
         "  exit_code INTEGER NOT NULL DEFAULT 0,"
         "  log TEXT NOT NULL DEFAULT '',"
         "  error TEXT NOT NULL DEFAULT ''"
         ");");

    exec("CREATE TABLE IF NOT EXISTS profiles ("
         "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
         "  name TEXT UNIQUE NOT NULL,"
         "  description TEXT NOT NULL DEFAULT '',"
         "  packages_json TEXT NOT NULL DEFAULT '[]',"
         "  config_json TEXT NOT NULL DEFAULT '{}'"
         ");");

    exec("INSERT OR IGNORE INTO schema_version(version) VALUES (1);");
    (void)kSchemaVersion;
}

int PackageDB::schema_version() const {
    if (!db_) return 0;
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(MAX(version), 0) FROM schema_version;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return sqlite3_column_int(g.stmt, 0);
    }
    return 0;
}

std::int64_t PackageDB::upsert_package(const PackageRecord& pkg) {
    if (!db_ || pkg.winget_id.empty()) return 0;
    const char* sql =
        "INSERT INTO packages (name, winget_id, installed_version, available_version, source, install_location, install_method, status) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(winget_id) DO UPDATE SET "
        "  name=excluded.name,"
        "  installed_version=excluded.installed_version,"
        "  available_version=excluded.available_version,"
        "  source=excluded.source,"
        "  install_location=excluded.install_location,"
        "  install_method=excluded.install_method,"
        "  status=excluded.status;";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        last_error_ = sqlite3_errmsg(db_);
        return 0;
    }
    sqlite3_bind_text(g.stmt, 1, pkg.name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, pkg.winget_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 3, pkg.installed_version.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 4, pkg.available_version.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 5, pkg.source.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 6, pkg.install_location.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 7, pkg.install_method.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 8, pkg.status.c_str(), -1, SQLITE_TRANSIENT);

    if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        last_error_ = sqlite3_errmsg(db_);
        return 0;
    }
    PackageRecord found;
    if (find_package(pkg.winget_id, found)) return found.id;
    return sqlite3_last_insert_rowid(db_);
}

bool PackageDB::remove_package(const std::string& name_or_winget_id) {
    if (!db_) return false;
    // Prefer exact winget_id match first so name collisions cannot delete multiple/wrong rows.
    {
        const char* sql_id = "DELETE FROM packages WHERE lower(winget_id) = lower(?);";
        StmtGuard g;
        if (sqlite3_prepare_v2(db_, sql_id, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(g.stmt, 1, name_or_winget_id.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(g.stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0) return true;
    }
    const char* sql_name =
        "DELETE FROM packages WHERE id = ("
        "  SELECT id FROM packages WHERE lower(name) = lower(?) LIMIT 1"
        ");";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql_name, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, name_or_winget_id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
}

std::vector<PackageRecord> PackageDB::list_packages() const {
    std::vector<PackageRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT id, name, winget_id, installed_version, available_version, source, install_date, install_location, install_method, status "
        "FROM packages ORDER BY lower(name);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        PackageRecord p;
        p.id = sqlite3_column_int64(g.stmt, 0);
        p.name = col_text(g.stmt, 1);
        p.winget_id = col_text(g.stmt, 2);
        p.installed_version = col_text(g.stmt, 3);
        p.available_version = col_text(g.stmt, 4);
        p.source = col_text(g.stmt, 5);
        p.install_date = col_text(g.stmt, 6);
        p.install_location = col_text(g.stmt, 7);
        p.install_method = col_text(g.stmt, 8);
        p.status = col_text(g.stmt, 9);
        out.push_back(std::move(p));
    }
    return out;
}

bool PackageDB::find_package(const std::string& name_or_winget_id, PackageRecord& out) const {
    if (!db_) return false;
    const char* sql =
        "SELECT id, name, winget_id, installed_version, available_version, source, install_date, install_location, install_method, status "
        "FROM packages WHERE lower(winget_id) = lower(?) OR lower(name) = lower(?) LIMIT 1;";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, name_or_winget_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, name_or_winget_id.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) != SQLITE_ROW) return false;
    out.id = sqlite3_column_int64(g.stmt, 0);
    out.name = col_text(g.stmt, 1);
    out.winget_id = col_text(g.stmt, 2);
    out.installed_version = col_text(g.stmt, 3);
    out.available_version = col_text(g.stmt, 4);
    out.source = col_text(g.stmt, 5);
    out.install_date = col_text(g.stmt, 6);
    out.install_location = col_text(g.stmt, 7);
    out.install_method = col_text(g.stmt, 8);
    out.status = col_text(g.stmt, 9);
    return true;
}

std::int64_t PackageDB::upsert_dependency(const DependencyRecord& dep) {
    if (!db_ || dep.name.empty()) return 0;
    const char* sql =
        "INSERT INTO dependencies (name, version, arch, location, source, ownership, detection_info) "
        "VALUES (?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(name) DO UPDATE SET "
        "  version=CASE WHEN excluded.version != '' THEN excluded.version ELSE dependencies.version END,"
        "  arch=excluded.arch,"
        "  location=CASE WHEN excluded.location != '' THEN excluded.location ELSE dependencies.location END,"
        "  source=CASE WHEN excluded.source != '' THEN excluded.source ELSE dependencies.source END,"
        "  ownership=CASE WHEN dependencies.ownership = 'pre-existing' THEN 'pre-existing' "
        "                 WHEN excluded.ownership != '' THEN excluded.ownership "
        "                 ELSE dependencies.ownership END,"
        "  detection_info=excluded.detection_info;";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_text(g.stmt, 1, dep.name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, dep.version.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 3, dep.arch.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 4, dep.location.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 5, dep.source.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 6, dep.ownership.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 7, dep.detection_info.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) != SQLITE_DONE) return 0;
    DependencyRecord found;
    if (find_dependency(dep.name, found)) return found.id;
    return sqlite3_last_insert_rowid(db_);
}

std::vector<DependencyRecord> PackageDB::list_dependencies() const {
    std::vector<DependencyRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT d.id, d.name, d.version, d.arch, d.location, d.source, d.ownership, d.detection_info, "
        "  (SELECT COUNT(*) FROM package_dependencies pd WHERE pd.dependency_id = d.id) AS rc "
        "FROM dependencies d ORDER BY lower(d.name);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        DependencyRecord d;
        d.id = sqlite3_column_int64(g.stmt, 0);
        d.name = col_text(g.stmt, 1);
        d.version = col_text(g.stmt, 2);
        d.arch = col_text(g.stmt, 3);
        d.location = col_text(g.stmt, 4);
        d.source = col_text(g.stmt, 5);
        d.ownership = col_text(g.stmt, 6);
        d.detection_info = col_text(g.stmt, 7);
        d.ref_count = sqlite3_column_int(g.stmt, 8);
        out.push_back(std::move(d));
    }
    return out;
}

bool PackageDB::find_dependency(const std::string& name, DependencyRecord& out) const {
    if (!db_) return false;
    const char* sql =
        "SELECT d.id, d.name, d.version, d.arch, d.location, d.source, d.ownership, d.detection_info, "
        "  (SELECT COUNT(*) FROM package_dependencies pd WHERE pd.dependency_id = d.id) AS rc "
        "FROM dependencies d WHERE lower(d.name) = lower(?) LIMIT 1;";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) != SQLITE_ROW) return false;
    out.id = sqlite3_column_int64(g.stmt, 0);
    out.name = col_text(g.stmt, 1);
    out.version = col_text(g.stmt, 2);
    out.arch = col_text(g.stmt, 3);
    out.location = col_text(g.stmt, 4);
    out.source = col_text(g.stmt, 5);
    out.ownership = col_text(g.stmt, 6);
    out.detection_info = col_text(g.stmt, 7);
    out.ref_count = sqlite3_column_int(g.stmt, 8);
    return true;
}

bool PackageDB::link_dependency(std::int64_t package_id,
                                std::int64_t dependency_id,
                                const std::string& required_version,
                                const std::string& rel_type) {
    if (!db_ || package_id <= 0 || dependency_id <= 0) return false;
    const char* sql =
        "INSERT OR REPLACE INTO package_dependencies (package_id, dependency_id, required_version, relationship_type) "
        "VALUES (?, ?, ?, ?);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(g.stmt, 1, package_id);
    sqlite3_bind_int64(g.stmt, 2, dependency_id);
    sqlite3_bind_text(g.stmt, 3, required_version.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 4, rel_type.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<DependencyRecord> PackageDB::deps_for_package(std::int64_t package_id) const {
    std::vector<DependencyRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT d.id, d.name, d.version, d.arch, d.location, d.source, d.ownership, d.detection_info, "
        "  (SELECT COUNT(*) FROM package_dependencies pd2 WHERE pd2.dependency_id = d.id) AS rc "
        "FROM dependencies d "
        "JOIN package_dependencies pd ON pd.dependency_id = d.id "
        "WHERE pd.package_id = ? ORDER BY lower(d.name);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(g.stmt, 1, package_id);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        DependencyRecord d;
        d.id = sqlite3_column_int64(g.stmt, 0);
        d.name = col_text(g.stmt, 1);
        d.version = col_text(g.stmt, 2);
        d.arch = col_text(g.stmt, 3);
        d.location = col_text(g.stmt, 4);
        d.source = col_text(g.stmt, 5);
        d.ownership = col_text(g.stmt, 6);
        d.detection_info = col_text(g.stmt, 7);
        d.ref_count = sqlite3_column_int(g.stmt, 8);
        out.push_back(std::move(d));
    }
    return out;
}

std::vector<PackageRecord> PackageDB::consumers_of_dependency(std::int64_t dependency_id) const {
    std::vector<PackageRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT p.id, p.name, p.winget_id, p.installed_version, p.available_version, p.source, p.install_date, p.install_location, p.install_method, p.status "
        "FROM packages p "
        "JOIN package_dependencies pd ON pd.package_id = p.id "
        "WHERE pd.dependency_id = ? ORDER BY lower(p.name);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(g.stmt, 1, dependency_id);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        PackageRecord p;
        p.id = sqlite3_column_int64(g.stmt, 0);
        p.name = col_text(g.stmt, 1);
        p.winget_id = col_text(g.stmt, 2);
        p.installed_version = col_text(g.stmt, 3);
        p.available_version = col_text(g.stmt, 4);
        p.source = col_text(g.stmt, 5);
        p.install_date = col_text(g.stmt, 6);
        p.install_location = col_text(g.stmt, 7);
        p.install_method = col_text(g.stmt, 8);
        p.status = col_text(g.stmt, 9);
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<DependencyRecord> PackageDB::orphan_managed_dependencies() const {
    // Safety rule: ONLY dependencies explicitly owned by IGRIS ("igris-managed")
    // with zero registered consumers are eligible for cleanup.
    std::vector<DependencyRecord> out;
    for (auto& d : list_dependencies()) {
        if (d.ownership == "igris-managed" && d.ref_count == 0) {
            out.push_back(std::move(d));
        }
    }
    return out;
}

bool PackageDB::remove_dependency_if_safe(std::int64_t dependency_id) {
    if (!db_) return false;
    const char* sql =
        "DELETE FROM dependencies "
        "WHERE id = ? AND ownership = 'igris-managed' "
        "  AND NOT EXISTS (SELECT 1 FROM package_dependencies WHERE dependency_id = ?);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(g.stmt, 1, dependency_id);
    sqlite3_bind_int64(g.stmt, 2, dependency_id);
    return sqlite3_step(g.stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
}

void PackageDB::record_history(const std::string& package_key,
                               const std::string& operation,
                               int exit_code,
                               const std::string& log,
                               const std::string& error) {
    if (!db_) return;
    const char* sql =
        "INSERT INTO history (package_key, operation, exit_code, log, error) VALUES (?, ?, ?, ?, ?);";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return;
    sqlite3_bind_text(g.stmt, 1, package_key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, operation.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(g.stmt, 3, exit_code);
    sqlite3_bind_text(g.stmt, 4, log.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 5, error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(g.stmt);
}

std::vector<HistoryRecord> PackageDB::list_history(int limit) const {
    std::vector<HistoryRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT id, package_key, operation, started_at, finished_at, exit_code, log, error "
        "FROM history ORDER BY id DESC LIMIT ?;";
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(g.stmt, 1, limit);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        HistoryRecord h;
        h.id = sqlite3_column_int64(g.stmt, 0);
        h.package_key = col_text(g.stmt, 1);
        h.operation = col_text(g.stmt, 2);
        h.started_at = col_text(g.stmt, 3);
        h.finished_at = col_text(g.stmt, 4);
        h.exit_code = sqlite3_column_int(g.stmt, 5);
        h.log = col_text(g.stmt, 6);
        h.error = col_text(g.stmt, 7);
        out.push_back(std::move(h));
    }
    return out;
}

bool PackageDB::check_integrity(std::string& out_report) const {
    if (!db_) {
        out_report = "database closed";
        return false;
    }
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "PRAGMA integrity_check;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        out_report = sqlite3_errmsg(db_);
        return false;
    }
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out_report = col_text(g.stmt, 0);
        return out_report == "ok";
    }
    out_report = "unknown integrity result";
    return false;
}

bool PackageDB::backup_to(const std::string& dst_path) const {
    if (!db_ || dst_path.empty()) {
        last_error_ = "database closed or empty destination path";
        return false;
    }
    const auto parent = std::filesystem::path(dst_path).parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    sqlite3* dst = nullptr;
    if (sqlite3_open(dst_path.c_str(), &dst) != SQLITE_OK) {
        last_error_ = dst ? sqlite3_errmsg(dst) : "failed to open backup destination";
        if (dst) sqlite3_close(dst);
        return false;
    }
    sqlite3_backup* bk = sqlite3_backup_init(dst, "main", db_, "main");
    if (!bk) {
        last_error_ = sqlite3_errmsg(dst);
        sqlite3_close(dst);
        return false;
    }
    const int rc = sqlite3_backup_step(bk, -1);
    const int finish_rc = sqlite3_backup_finish(bk);
    sqlite3_close(dst);
    if (rc != SQLITE_DONE || finish_rc != SQLITE_OK) {
        last_error_ = sqlite3_errstr(rc != SQLITE_DONE ? rc : finish_rc);
        return false;
    }
    return true;
}

} // namespace igris::pm
