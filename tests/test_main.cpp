#include "net.hpp"
#include "pm/db.hpp"
#include "pm/deps.hpp"
#include "pm/env.hpp"
#include "pm/installer.hpp"
#include "pm/process.hpp"
#include "pm/profiles.hpp"
#include "pm/sources.hpp"
#include "pm/winget.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

int g_failed = 0;

void check(bool cond, const char* name) {
    if (!cond) {
        std::cerr << "[FAIL] " << name << "\n";
        ++g_failed;
    } else {
        std::cout << "[PASS] " << name << "\n";
    }
}

void test_process_helpers() {
    check(igris::pm::quote_win_arg("simple") == "simple", "quote simple arg");
    check(igris::pm::quote_win_arg("hello world") == "\"hello world\"", "quote spaced arg");
    check(igris::pm::strip_ansi("\x1b[31mOK\x1b[0m\r\n") == "OK\n", "strip ANSI & CR");
}

void test_winget_parser() {
    const std::string sample =
        "Name                         Id                          Version  Source\r\n"
        "-------------------------------------------------------------------------\r\n"
        "Microsoft Visual Studio Code Microsoft.VisualStudioCode  1.95.0   winget\r\n"
        "Git                          Git.Git                     2.47.0   winget\r\n";
    const auto rows = igris::pm::parse_winget_table(sample);
    check(rows.size() == 2, "winget table row count");
    if (rows.size() == 2) {
        check(rows[0].id == "Microsoft.VisualStudioCode", "winget parse first id");
        check(rows[0].version == "1.95.0", "winget parse first version");
        check(rows[1].id == "Git.Git", "winget parse second id");
    }
}

void test_pm_db_and_safe_deps() {
    igris::pm::PackageDB db(":memory:");
    check(db.is_open(), "PackageDB opens in-memory");
    check(db.schema_version() == 1, "PackageDB schema v1");

    std::string integrity;
    check(db.check_integrity(integrity), "PackageDB integrity ok");

    // Register shared pre-existing runtime + IGRIS-managed dep
    igris::pm::DependencyRecord vc;
    vc.name = "vcruntime";
    vc.version = "14.x";
    vc.ownership = "pre-existing";
    const auto vc_id = db.upsert_dependency(vc);

    igris::pm::DependencyRecord managed;
    managed.name = "custom-lib";
    managed.version = "1.0.0";
    managed.ownership = "igris-managed";
    const auto m_id = db.upsert_dependency(managed);

    // Link three apps to the SAME vcruntime
    igris::pm::PackageRecord a{0, "App A", "Vendor.AppA", "1.0", "", "winget", "", "", "winget", "installed"};
    igris::pm::PackageRecord b{0, "App B", "Vendor.AppB", "2.0", "", "winget", "", "", "winget", "installed"};
    const auto a_id = db.upsert_package(a);
    const auto b_id = db.upsert_package(b);
    check(db.link_dependency(a_id, vc_id), "link App A -> vcruntime");
    check(db.link_dependency(b_id, vc_id), "link App B -> vcruntime");
    check(db.link_dependency(a_id, m_id), "link App A -> custom-lib");

    check(db.consumers_of_dependency(vc_id).size() == 2, "vcruntime shared by 2 apps");
    check(db.orphan_managed_dependencies().empty(), "no orphan managed deps while linked");

    // Uninstall App A -> custom-lib becomes orphan, vcruntime still has App B
    check(db.remove_package("Vendor.AppA"), "remove App A");
    check(db.consumers_of_dependency(vc_id).size() == 1, "vcruntime preserved for App B");
    check(db.orphan_managed_dependencies().size() == 1, "custom-lib detected as orphan");

    // Safety invariant: NEVER remove pre-existing dep even after all apps removed
    check(db.remove_package("Vendor.AppB"), "remove App B");
    check(!db.remove_dependency_if_safe(vc_id), "refuse to delete pre-existing vcruntime");
    check(db.remove_dependency_if_safe(m_id), "safely delete orphan igris-managed dep");

    // History tracking
    db.record_history("Vendor.AppA", "install", 0, "ok");
    check(db.list_history(10).size() == 1, "history recorded");
}

void test_runtime_inference_and_net() {
    const auto deps = igris::pm::infer_known_runtimes("Microsoft.VisualStudioCode");
    check(!deps.empty() && deps[0] == "vcruntime", "infer vcruntime for vscode");
    check(scout::normalize_url("example.com") == "https://example.com", "normalize_url");
    check(scout::is_blocked_url("https://doubleclick.net/ad"), "adblock domain check");
}

void test_phases_3_4_5() {
    // Phase 3 helper
    check(igris::pm::hex_equals_ci("AbCd01", "abcd01"), "hex_equals_ci match");
    check(!igris::pm::hex_equals_ci("abcd", "abce"), "hex_equals_ci mismatch");

    // Phase 4 PATH inspector (duplicate & non-existent detection)
    const auto entries = igris::pm::inspect_path_string("C:\\NoSuchDir_IGRIS_1;C:\\NoSuchDir_IGRIS_1\\");
    check(entries.size() == 2, "env path entry count");
    if (entries.size() == 2) {
        check(!entries[0].exists, "env detects broken path");
        check(entries[1].duplicate, "env detects duplicate path");
    }

    // Phase 5 profile JSON round-trip
    igris::pm::ProfileRecord orig{"developer", "Dev setup", {"Microsoft.VisualStudioCode", "Git.Git"}};
    const std::string json = igris::pm::serialize_profile_json(orig);
    igris::pm::ProfileRecord parsed;
    check(igris::pm::parse_profile_json(json, parsed), "profile parse ok");
    check(parsed.name == "developer", "profile name roundtrip");
    check(parsed.packages.size() == 2 && parsed.packages[1] == "Git.Git", "profile packages roundtrip");

    // Multi-source parsers (Scoop & GitHub)
    const auto sh = igris::pm::parse_scoop_search(
        "Results from local buckets...\nName   Version\n----   -------\nripgrep 14.1.1\nfd     10.2.0\n");
    check(sh.size() == 2 && sh[0].id == "ripgrep", "scoop search parser");

    const auto gh = igris::pm::parse_github_search_json(
        "{\"items\":[{\"full_name\":\"BurntSushi/ripgrep\"},{\"full_name\":\"sharkdp/fd\"}]}");
    check(gh.size() == 2 && gh[0].id == "BurntSushi/ripgrep", "github search json parser");
}

} // namespace

int main() {
    test_process_helpers();
    test_winget_parser();
    test_pm_db_and_safe_deps();
    test_runtime_inference_and_net();
    test_phases_3_4_5();
    if (g_failed > 0) {
        std::cerr << g_failed << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All IGRIS tests passed.\n";
    return 0;
}
