#pragma once

#include "process.hpp"

#include <string>
#include <vector>

namespace igris::pm {

struct PackageSourceInfo {
    std::string name;      // "winget", "scoop", "choco", "internet"
    std::string path;
    bool available = false;
    std::string note;
};

struct SourceSearchHit {
    std::string source;    // "winget", "scoop", "choco", "github"
    std::string name;
    std::string id;        // winget ID, scoop app, choco pkg, or GitHub owner/repo
    std::string version;
    std::string extra;     // description or URL
};

// Detect all package managers available on this Windows machine.
std::vector<PackageSourceInfo> detect_package_sources();

// Scoop helpers (portable & CLI apps).
bool scoop_available();
std::vector<SourceSearchHit> scoop_search(const std::string& query);
ProcessResult scoop_install(const std::string& pkg);
ProcessResult scoop_uninstall(const std::string& pkg);

// Chocolatey helpers.
bool choco_available();
std::vector<SourceSearchHit> choco_search(const std::string& query);
ProcessResult choco_install(const std::string& pkg);
ProcessResult choco_uninstall(const std::string& pkg);

// Online GitHub repository/tool search via native WinHTTP HTTP/2.
std::vector<SourceSearchHit> github_search(const std::string& query);

// Parse helpers (exposed for unit tests).
std::vector<SourceSearchHit> parse_scoop_search(const std::string& output);
std::vector<SourceSearchHit> parse_github_search_json(const std::string& json);

// CLI command: `igris sources`
int cmd_sources(int argc, char** argv);

} // namespace igris::pm
