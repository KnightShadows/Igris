#pragma once

#include "process.hpp"

#include <string>
#include <vector>

namespace igris::pm {

struct WingetEntry {
    std::string name;
    std::string id;
    std::string version;
    std::string available_version;
    std::string source;
};

// Locate winget.exe on the system.
std::string find_winget_exe();

// Parse WinGet fixed-width table output (used by search, list, upgrade).
std::vector<WingetEntry> parse_winget_table(const std::string& raw_output);

// WinGet operations (safe CreateProcess invocation, never shell strings).
std::vector<WingetEntry> winget_search(const std::string& query, std::string& out_error);
std::vector<WingetEntry> winget_list(std::string& out_error);
std::vector<WingetEntry> winget_outdated(std::string& out_error);
std::string winget_info(const std::string& package_id, bool& ok);
ProcessResult winget_install(const std::string& package_id, const std::string& version = "");
ProcessResult winget_uninstall(const std::string& package_id);
ProcessResult winget_upgrade(const std::string& package_id);
ProcessResult winget_upgrade_all();

} // namespace igris::pm
