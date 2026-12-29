#include "cli.hpp"
#include "db.hpp"
#include "deps.hpp"
#include "installer.hpp"
#include "process.hpp"
#include "safe_bridge.hpp"
#include "sources.hpp"
#include "winget.hpp"

#include <algorithm>
#include <future>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

bool has_flag(int argc, char** argv, const char* a, const char* b = nullptr) {
    for (int i = 2; i < argc; ++i) {
        const std::string s = argv[i];
        if (s == a || (b && s == b)) return true;
    }
    return false;
}

std::string json_esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

std::string first_positional(int argc, char** argv, int start = 2) {
    for (int i = start; i < argc; ++i) {
        const std::string s = argv[i];
        if (!s.empty() && s.front() != '-') return s;
    }
    return "";
}

std::string lookup_alias(const std::string& q) {
    std::string k = q;
    for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (k == "vscode" || k == "code") return "Microsoft.VisualStudioCode";
    if (k == "choco" || k == "chocolatey") return "Chocolatey.Chocolatey";
    if (k == "rust" || k == "rustup" || k == "cargo") return "Rustlang.Rustup";
    if (k == "git") return "Git.Git";
    if (k == "node" || k == "nodejs") return "OpenJS.NodeJS.LTS";
    if (k == "bun") return "Oven-sh.Bun";
    if (k == "uv") return "astral-sh.uv";
    if (k == "7zip" || k == "7z") return "7zip.7zip";
    if (k == "vlc") return "VideoLAN.VLC";
    if (k == "firefox") return "Mozilla.Firefox";
    if (k == "chrome") return "Google.Chrome";
    if (k == "ffmpeg") return "Gyan.FFmpeg";
    return "";
}

std::string resolve_package_id(const std::string& query, std::string& out_name, std::string& out_err, bool& out_ambiguous) {
    out_err.clear();
    out_ambiguous = false;
    out_name = query;

    // 1. Exact WinGet ID format already provided (contains '.')
    if (query.find('.') != std::string::npos && query.find(' ') == std::string::npos) {
        return query;
    }
    // 2. Well-known shorthand aliases (prevents installing wrong fuzzy matches)
    const std::string alias = lookup_alias(query);
    if (!alias.empty()) {
        out_name = alias;
        return alias;
    }

    const auto matches = winget_search(query, out_err);
    if (matches.empty()) {
        if (out_err.empty()) out_err = "No WinGet package found for '" + query + "'.";
        return "";
    }
    auto eq_ci = [](const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) !=
                std::tolower(static_cast<unsigned char>(b[i]))) return false;
        }
        return true;
    };
    for (const auto& m : matches) {
        if (eq_ci(m.id, query) || eq_ci(m.name, query)) {
            out_name = m.name;
            return m.id;
        }
    }
    if (matches.size() == 1) {
        out_name = matches.front().name;
        return matches.front().id;
    }
    // Refuse to silently install a random fuzzy match — show clear choices instead!
    out_ambiguous = true;
    std::string msg = "Multiple packages match '" + query + "'. Specify an exact ID:\n";
    for (std::size_t i = 0; i < matches.size() && i < 10; ++i) {
        msg += "  igris install " + matches[i].id + "   (" + matches[i].name + " " + matches[i].version + ")\n";
    }
    out_err = msg;
    return "";
}

void print_entries(const std::vector<WingetEntry>& entries, bool json, bool show_avail) {
    if (json) {
        std::cout << "[";
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (i > 0) std::cout << ",";
            const auto& e = entries[i];
            std::cout << "{\"name\":\"" << json_esc(e.name)
                      << "\",\"id\":\"" << json_esc(e.id)
                      << "\",\"version\":\"" << json_esc(e.version)
                      << "\",\"available\":\"" << json_esc(e.available_version)
                      << "\",\"source\":\"" << json_esc(e.source) << "\"}";
        }
        std::cout << "]\n";
        return;
    }
    if (entries.empty()) {
        std::cout << "No packages found.\n";
        return;
    }
    std::cout << std::left << std::setw(34) << "NAME"
              << std::setw(36) << "ID"
              << std::setw(16) << "VERSION";
    if (show_avail) std::cout << std::setw(16) << "AVAILABLE";
    std::cout << "\n" << std::string(show_avail ? 102 : 86, '-') << "\n";
    for (const auto& e : entries) {
        std::string nm = e.name.size() > 32 ? e.name.substr(0, 31) + "~" : e.name;
        std::string id = e.id.size() > 34 ? e.id.substr(0, 33) + "~" : e.id;
        std::cout << std::left << std::setw(34) << nm
                  << std::setw(36) << id
                  << std::setw(16) << e.version;
        if (show_avail) std::cout << std::setw(16) << e.available_version;
        std::cout << "\n";
    }
}

} // namespace

int cmd_pm_search(int argc, char** argv) {
    const std::string q = first_positional(argc, argv);
    if (q.empty()) {
        std::cerr << "Usage: igris search <query> [--json] [--online]\n";
        return 1;
    }
    const bool json = has_flag(argc, argv, "--json");
    const bool force_online = has_flag(argc, argv, "--online");

    // Query installed package managers concurrently for lowest latency.
    auto winget_fut = std::async(std::launch::async, [q]() {
        std::string e;
        return winget_search(q, e);
    });
    std::future<std::vector<SourceSearchHit>> scoop_fut;
    if (scoop_available()) {
        scoop_fut = std::async(std::launch::async, [q]() { return scoop_search(q); });
    }
    std::future<std::vector<SourceSearchHit>> choco_fut;
    if (choco_available()) {
        choco_fut = std::async(std::launch::async, [q]() { return choco_search(q); });
    }
    std::future<std::vector<SourceSearchHit>> gh_fut;
    if (force_online) {
        gh_fut = std::async(std::launch::async, [q]() { return github_search(q); });
    }

    auto entries = winget_fut.get();
    std::vector<SourceSearchHit> hits;
    if (scoop_fut.valid()) {
        auto sh = scoop_fut.get();
        hits.insert(hits.end(), sh.begin(), sh.end());
    }
    if (choco_fut.valid()) {
        auto ch = choco_fut.get();
        hits.insert(hits.end(), ch.begin(), ch.end());
    }
    if (gh_fut.valid()) {
        auto gh = gh_fut.get();
        hits.insert(hits.end(), gh.begin(), gh.end());
    } else if (entries.empty() && hits.empty()) {
        auto gh = github_search(q);
        hits.insert(hits.end(), gh.begin(), gh.end());
    }

    if (json) {
        bool first = true;
        std::cout << "[";
        for (const auto& e : entries) {
            if (!first) std::cout << ",";
            first = false;
            std::cout << "{\"source\":\"" << json_esc(e.source.empty() ? "winget" : e.source)
                      << "\",\"name\":\"" << json_esc(e.name)
                      << "\",\"id\":\"" << json_esc(e.id)
                      << "\",\"version\":\"" << json_esc(e.version)
                      << "\",\"url\":\"\"}";
        }
        for (const auto& h : hits) {
            if (!first) std::cout << ",";
            first = false;
            std::cout << "{\"source\":\"" << json_esc(h.source)
                      << "\",\"name\":\"" << json_esc(h.name)
                      << "\",\"id\":\"" << json_esc(h.id)
                      << "\",\"version\":\"" << json_esc(h.version)
                      << "\",\"url\":\"" << json_esc(h.extra) << "\"}";
        }
        std::cout << "]\n";
        return 0;
    }

    if (!entries.empty()) {
        print_entries(entries, false, false);
        std::cout << "\n";
    }
    if (hits.empty() && entries.empty()) {
        std::cout << "No packages found in WinGet, Scoop, Chocolatey, or GitHub for '" << q << "'.\n";
        return 1;
    }
    if (!hits.empty()) {
        std::cout << "Online / Alternative Sources:\n" << std::string(78, '-') << "\n";
        for (const auto& h : hits) {
            std::cout << "  [" << std::setw(6) << std::left << h.source << "] "
                      << std::setw(34) << h.id << " "
                      << (h.extra.empty() ? h.version : h.extra) << "\n";
        }
    }
    return 0;
}

int cmd_install(int argc, char** argv) {
    std::string query;
    std::string version;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--id" && i + 1 < argc) {
            query = argv[++i];
        } else if (a == "--version" && i + 1 < argc) {
            version = argv[++i];
        } else if (a == "-e" || a == "--exact" || a == "-q" || a == "--quiet" || a == "--allow-script") {
            // handled below
        } else if (a == "--sha256" || a == "--name" || a == "--dir") {
            if (i + 1 >= argc) {
                std::cerr << "Error: missing value for " << a << "\n";
                return 1;
            }
            ++i;
        } else if (query.empty() && !a.empty() && a.front() != '-') {
            query = a;
        }
    }
    if (query.empty()) {
        std::cerr << "Usage: igris install <package|id|url|file> [--id <id>] [--version ver] [--sha256 hex] [--allow-script] [--quiet]\n";
        return 1;
    }
    // Seamlessly route URLs and direct installer files (.exe/.msi/.zip/.ps1) to install-file,
    // filtering out winget-only flags so cmd_install_file does not reject them.
    const bool is_url = (query.rfind("http://", 0) == 0 || query.rfind("https://", 0) == 0);
    const std::string kind = igris::safe::detect_installer(query);
    if (is_url || kind == "exe" || kind == "msi" || kind == "zip" || kind == "ps1") {
        std::vector<char*> fwd;
        fwd.push_back(argv[0]);
        fwd.push_back(argv[1]);
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "-e" || a == "--exact" || a == "-q" || a == "--quiet") continue;
            if ((a == "--id" || a == "--version") && i + 1 < argc) { ++i; continue; }
            fwd.push_back(argv[i]);
        }
        return cmd_install_file(static_cast<int>(fwd.size()), fwd.data());
    }
    const bool quiet = has_flag(argc, argv, "-q", "--quiet");

    PackageDB db;
    if (!quiet) std::cout << "IGRIS v0.2.0\n\nResolving package...\n";

    std::string resolved_name;
    std::string err;
    bool ambiguous = false;
    std::string pkg_id = resolve_package_id(query, resolved_name, err, ambiguous);
    std::string winning_source = "winget";
    if (pkg_id.empty() && ambiguous) {
        std::cerr << err;
        return 1;
    }
    if (pkg_id.empty()) {
        // Auto-fallback to Scoop or Chocolatey if installed
        if (scoop_available()) {
            const auto sh = scoop_search(query);
            if (!sh.empty()) {
                pkg_id = sh.front().id;
                resolved_name = sh.front().name;
                winning_source = "scoop";
            }
        }
        if (pkg_id.empty() && choco_available()) {
            const auto ch = choco_search(query);
            if (!ch.empty()) {
                pkg_id = ch.front().id;
                resolved_name = ch.front().name;
                winning_source = "choco";
            }
        }
    }
    if (pkg_id.empty()) {
        std::cerr << "Not found in local package managers. Searching GitHub online...\n";
        const auto gh = github_search(query);
        for (const auto& h : gh) {
            std::cerr << "  [github] " << h.id << "  ->  " << h.extra << "\n";
        }
        std::cerr << "Tip: download a release asset and run: igris install-file <url>\n";
        return 1;
    }
    if (!quiet) {
        std::cout << "  Package: " << pkg_id << "\n"
                  << "  Source:  " << winning_source << "\n\nChecking dependencies...\n";
    }

    sync_detected_runtimes(db);
    const auto known_deps = infer_known_runtimes(pkg_id);
    for (const auto& dn : known_deps) {
        DependencyRecord dr;
        if (db.find_dependency(dn, dr) && !quiet) {
            std::cout << "  [OK] " << dr.name << " (" << dr.ownership << ", " << dr.version << ")\n";
        }
    }

    if (!quiet) std::cout << "\nInstalling package...\n";
    const auto pr = (winning_source == "scoop")
                        ? scoop_install(pkg_id)
                        : ((winning_source == "choco") ? choco_install(pkg_id) : winget_install(pkg_id, version));
    const std::string clean_out = strip_ansi(pr.stdout_text);
    const std::string clean_err = strip_ansi(pr.stderr_text);
    // WinGet exit -1978335189 (0x8A15002B) = already installed and no newer version available.
    const bool already_up_to_date =
        (winning_source == "winget" &&
         (pr.exit_code == -1978335189 ||
          clean_out.find("No available upgrade found") != std::string::npos));
    db.record_history(pkg_id, "install:" + winning_source, already_up_to_date ? 0 : pr.exit_code, clean_out, clean_err);
    if (!already_up_to_date && (!pr.launched || pr.exit_code != 0)) {
        std::cerr << "  [FAIL] Installation failed (exit " << pr.exit_code << ")\n";
        if (!pr.error.empty()) std::cerr << "  " << pr.error << "\n";
        if (!clean_out.empty()) std::cerr << clean_out << "\n";
        return 1;
    }

    PackageRecord rec;
    rec.name = resolved_name.empty() ? pkg_id : resolved_name;
    rec.winget_id = pkg_id;
    rec.installed_version = version;
    rec.source = winning_source;
    rec.install_method = winning_source;
    rec.status = "installed";
    const auto db_pkg_id = db.upsert_package(rec);

    for (const auto& dn : known_deps) {
        DependencyRecord dr;
        if (db.find_dependency(dn, dr)) {
            db.link_dependency(db_pkg_id, dr.id, "*", "runtime");
        }
    }

    if (!quiet) {
        std::cout << (already_up_to_date
                          ? "  [OK] Already installed and up to date\n"
                          : "  [OK] Installed and verified\n")
                  << "  [OK] Registered in IGRIS database (" << db.path() << ")\n\n"
                  << "Completed successfully in " << std::fixed << std::setprecision(1)
                  << (pr.elapsed_ms / 1000.0) << "s.\n";
    }
    return 0;
}

int cmd_uninstall(int argc, char** argv) {
    const std::string query = first_positional(argc, argv);
    if (query.empty()) {
        std::cerr << "Usage: igris uninstall <package|id>\n";
        return 1;
    }
    PackageDB db;
    std::string resolved_name, err;
    PackageRecord existing;
    std::string pkg_id;
    std::string src = "winget";
    if (db.find_package(query, existing)) {
        pkg_id = existing.winget_id;
        resolved_name = existing.name;
        src = existing.source;
    } else {
        bool amb = false;
        pkg_id = resolve_package_id(query, resolved_name, err, amb);
    }
    if (pkg_id.empty()) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    if (src == "url" || src == "local") {
        db.remove_package(pkg_id);
        db.record_history(pkg_id, "uninstall:" + src, 0, "removed from DB", "");
        std::cout << "  [OK] Unregistered " << pkg_id << " from IGRIS database.\n";
        if (!existing.install_location.empty()) {
            std::cout << "  Note: remove files manually if still present at: " << existing.install_location << "\n";
        }
        return 0;
    }

    std::cout << "Uninstalling " << pkg_id << " (via " << src << ")...\n";
    const auto pr = (src == "scoop")
                        ? scoop_uninstall(pkg_id)
                        : ((src == "choco") ? choco_uninstall(pkg_id) : winget_uninstall(pkg_id));
    db.record_history(pkg_id, "uninstall:" + src, pr.exit_code, strip_ansi(pr.stdout_text), strip_ansi(pr.stderr_text));
    if (!pr.launched || pr.exit_code != 0) {
        std::cerr << "  [FAIL] Uninstall failed (exit " << pr.exit_code << ")\n";
        return 1;
    }
    db.remove_package(pkg_id);
    std::cout << "  [OK] Removed " << pkg_id << " (shared system runtimes preserved).\n";
    return 0;
}

int cmd_upgrade(int argc, char** argv) {
    const bool all = has_flag(argc, argv, "--all");
    PackageDB db;
    if (all) {
        std::cout << "Upgrading all packages via WinGet...\n";
        const auto pr = winget_upgrade_all();
        db.record_history("--all", "upgrade_all", pr.exit_code, strip_ansi(pr.stdout_text), strip_ansi(pr.stderr_text));
        std::cout << strip_ansi(pr.stdout_text);
        return (pr.launched && pr.exit_code == 0) ? 0 : 1;
    }
    const std::string query = first_positional(argc, argv);
    if (query.empty()) {
        std::cerr << "Usage: igris upgrade <package|id> | --all\n";
        return 1;
    }
    std::string resolved_name, err;
    bool amb = false;
    const std::string pkg_id = resolve_package_id(query, resolved_name, err, amb);
    if (pkg_id.empty()) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }
    std::cout << "Upgrading " << pkg_id << "...\n";
    const auto pr = winget_upgrade(pkg_id);
    db.record_history(pkg_id, "upgrade", pr.exit_code, strip_ansi(pr.stdout_text), strip_ansi(pr.stderr_text));
    std::cout << strip_ansi(pr.stdout_text);
    return (pr.launched && pr.exit_code == 0) ? 0 : 1;
}

int cmd_list(int argc, char** argv) {
    const bool json = has_flag(argc, argv, "--json");
    const bool igris_only = has_flag(argc, argv, "--igris-only");
    if (igris_only) {
        PackageDB db;
        const auto pkgs = db.list_packages();
        std::vector<WingetEntry> entries;
        for (const auto& p : pkgs) {
            entries.push_back(WingetEntry{p.name, p.winget_id, p.installed_version, p.available_version, p.source});
        }
        print_entries(entries, json, false);
        return 0;
    }
    std::string err;
    const auto entries = winget_list(err);
    if (!err.empty() && entries.empty()) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }
    print_entries(entries, json, false);
    return 0;
}

int cmd_info(int argc, char** argv) {
    const std::string query = first_positional(argc, argv);
    if (query.empty()) {
        std::cerr << "Usage: igris info <package|id>\n";
        return 1;
    }
    std::string resolved_name, err;
    bool amb = false;
    const std::string pkg_id = resolve_package_id(query, resolved_name, err, amb);
    if (pkg_id.empty()) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }
    bool ok = false;
    std::cout << winget_info(pkg_id, ok);
    return ok ? 0 : 1;
}

int cmd_outdated(int argc, char** argv) {
    const bool json = has_flag(argc, argv, "--json");
    std::string err;
    const auto entries = winget_outdated(err);
    if (!err.empty() && entries.empty()) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }
    print_entries(entries, json, true);
    return 0;
}

int cmd_history(int argc, char** argv) {
    const bool json = has_flag(argc, argv, "--json");
    PackageDB db;
    const auto rows = db.list_history(50);
    if (json) {
        std::cout << "[";
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (i > 0) std::cout << ",";
            const auto& h = rows[i];
            std::cout << "{\"id\":" << h.id
                      << ",\"package\":\"" << json_esc(h.package_key)
                      << "\",\"op\":\"" << json_esc(h.operation)
                      << "\",\"exit_code\":" << h.exit_code
                      << ",\"at\":\"" << json_esc(h.started_at) << "\"}";
        }
        std::cout << "]\n";
        return 0;
    }
    if (rows.empty()) {
        std::cout << "No operations recorded yet.\n";
        return 0;
    }
    for (const auto& h : rows) {
        std::cout << "[" << h.started_at << "] "
                  << std::setw(11) << std::left << h.operation
                  << "  " << h.package_key
                  << "  (exit=" << h.exit_code << ")\n";
    }
    return 0;
}

int cmd_doctor(int argc, char** argv) {
    (void)argc; (void)argv;
    PackageDB db;
    std::cout << "\nIGRIS Doctor\n" << std::string(40, '-') << "\n";
    std::cout << "  Admin privileges : " << (is_process_admin() ? "Yes (elevated)" : "No (standard user)") << "\n";
    std::cout << "  WinGet CLI       : " << find_winget_exe() << "\n";
    std::cout << "  Rust safety core : " << (igris::safe::is_available() ? "[OK] igris_safe.dll loaded" : "[MISS] not found") << "\n";
    std::cout << "  Database         : " << db.path() << " (schema v" << db.schema_version() << ")\n";
    std::string integrity;
    const bool ok = db.check_integrity(integrity);
    std::cout << "  DB integrity     : " << (ok ? "[OK] " : "[FAIL] ") << integrity << "\n";

    std::cout << "\nDetected Runtimes:\n";
    const auto rts = detect_system_runtimes();
    for (const auto& rt : rts) {
        std::cout << "  " << (rt.present ? "[OK]   " : "[MISS] ")
                  << std::setw(12) << std::left << rt.name
                  << (rt.present ? rt.version : "not found") << "\n";
    }
    sync_detected_runtimes(db);
    return ok ? 0 : 1;
}

int cmd_deps(int argc, char** argv) {
    PackageDB db;
    sync_detected_runtimes(db);
    const std::string sub = (argc >= 3) ? argv[2] : "check";

    if (sub == "check") {
        const auto deps = db.list_dependencies();
        std::cout << "IGRIS Shared Dependencies (" << deps.size() << "):\n";
        for (const auto& d : deps) {
            std::cout << "  " << std::setw(14) << std::left << d.name
                      << "  refs=" << d.ref_count
                      << "  owner=" << std::setw(14) << d.ownership
                      << "  " << d.version << "\n";
        }
        return 0;
    }
    if (sub == "cleanup") {
        const auto orphans = db.orphan_managed_dependencies();
        if (orphans.empty()) {
            std::cout << "No unused IGRIS-managed dependencies eligible for cleanup.\n"
                      << "(Pre-existing and external system runtimes are never auto-removed.)\n";
            return 0;
        }
        std::cout << "Unused IGRIS-managed dependencies (" << orphans.size() << "):\n";
        for (const auto& d : orphans) {
            std::cout << "  - " << d.name << " (" << d.version << ")\n";
        }
        return 0;
    }
    if ((sub == "tree" || sub == "why" || sub == "reverse") && argc >= 4) {
        const std::string target = argv[3];
        if (sub == "tree") {
            PackageRecord pkg;
            if (!db.find_package(target, pkg)) {
                std::cout << "Package '" << target << "' is not registered in IGRIS DB.\n";
                return 1;
            }
            std::cout << pkg.name << " (" << pkg.winget_id << ")\n";
            for (const auto& d : db.deps_for_package(pkg.id)) {
                std::cout << "  +-- " << d.name << " [" << d.ownership << "] " << d.version << "\n";
            }
            return 0;
        }
        DependencyRecord dep;
        if (!db.find_dependency(target, dep)) {
            std::cout << "Dependency '" << target << "' not found in IGRIS DB.\n";
            return 1;
        }
        const auto consumers = db.consumers_of_dependency(dep.id);
        std::cout << dep.name << " [" << dep.ownership << "] (" << consumers.size() << " registered consumer(s))\n";
        for (const auto& c : consumers) {
            std::cout << "  <-- " << c.name << " (" << c.winget_id << ")\n";
        }
        return 0;
    }

    std::cerr << "Usage: igris deps <check|cleanup|tree <pkg>|why <dep>|reverse <dep>>\n";
    return 1;
}

int cmd_sync(int argc, char** argv) {
    (void)argc; (void)argv;
    PackageDB db;
    std::cout << "Syncing IGRIS database with installed WinGet packages...\n";
    std::string err;
    const auto installed = winget_list(err);
    if (installed.empty() && !err.empty()) {
        std::cerr << "Error: " << err << "\n";
        return 1;
    }

    int updated = 0;
    for (const auto& e : installed) {
        PackageRecord rec;
        rec.name = e.name;
        rec.winget_id = e.id;
        rec.installed_version = e.version;
        rec.source = e.source.empty() ? "winget" : e.source;
        rec.install_method = rec.source;
        rec.status = "installed";
        if (db.upsert_package(rec) > 0) ++updated;
    }
    const int rts = sync_detected_runtimes(db);
    std::cout << "  [OK] Synced " << updated << " package(s) and " << rts << " runtime(s) -> " << db.path() << "\n";
    return 0;
}

} // namespace igris::pm
