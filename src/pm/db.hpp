#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct sqlite3;

namespace igris::pm {

struct PackageRecord {
    std::int64_t id = 0;
    std::string name;
    std::string winget_id;
    std::string installed_version;
    std::string available_version;
    std::string source = "winget";
    std::string install_date;
    std::string install_location;
    std::string install_method = "winget";
    std::string status = "installed";
};

struct DependencyRecord {
    std::int64_t id = 0;
    std::string name;
    std::string version;
    std::string arch = "x64";
    std::string location;
    std::string source = "system";
    // "igris-managed", "pre-existing", or "external"
    std::string ownership = "pre-existing";
    std::string detection_info;
    int ref_count = 0;
};

struct HistoryRecord {
    std::int64_t id = 0;
    std::string package_key;
    std::string operation;
    std::string started_at;
    std::string finished_at;
    int exit_code = 0;
    std::string log;
    std::string error;
};

// Default persistent database path: %USERPROFILE%\.igris\igris_pm.db
std::string default_pm_db_path();

class PackageDB {
public:
    explicit PackageDB(const std::string& path = default_pm_db_path());
    ~PackageDB();

    PackageDB(const PackageDB&) = delete;
    PackageDB& operator=(const PackageDB&) = delete;
    PackageDB(PackageDB&& other) noexcept;
    PackageDB& operator=(PackageDB&& other) noexcept;

    bool is_open() const { return db_ != nullptr; }
    const std::string& path() const { return path_; }
    const std::string& last_error() const { return last_error_; }
    int schema_version() const;

    // Packages
    std::int64_t upsert_package(const PackageRecord& pkg);
    bool remove_package(const std::string& name_or_winget_id);
    std::vector<PackageRecord> list_packages() const;
    bool find_package(const std::string& name_or_winget_id, PackageRecord& out) const;

    // Dependencies & relationships
    std::int64_t upsert_dependency(const DependencyRecord& dep);
    std::vector<DependencyRecord> list_dependencies() const;
    bool find_dependency(const std::string& name, DependencyRecord& out) const;
    bool link_dependency(std::int64_t package_id,
                         std::int64_t dependency_id,
                         const std::string& required_version = "*",
                         const std::string& rel_type = "runtime");
    std::vector<DependencyRecord> deps_for_package(std::int64_t package_id) const;
    std::vector<PackageRecord> consumers_of_dependency(std::int64_t dependency_id) const;
    std::vector<DependencyRecord> orphan_managed_dependencies() const;
    bool remove_dependency_if_safe(std::int64_t dependency_id);

    // History
    void record_history(const std::string& package_key,
                        const std::string& operation,
                        int exit_code,
                        const std::string& log,
                        const std::string& error = "");
    std::vector<HistoryRecord> list_history(int limit = 50) const;

    // Integrity check & atomic WAL-safe backup
    bool check_integrity(std::string& out_report) const;
    bool backup_to(const std::string& dst_path) const;

private:
    bool exec(const char* sql);
    void init_schema();

    sqlite3* db_ = nullptr;
    std::string path_;
    mutable std::string last_error_;
};

} // namespace igris::pm
