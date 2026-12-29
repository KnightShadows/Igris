#include "sources.hpp"
#include "winget.hpp"
#include "../net.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

std::string trim_copy(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string url_encode(const std::string& s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        }
    }
    return out;
}

std::string find_scoop_exe() {
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) {
        const auto p = std::filesystem::path(up) / "scoop" / "shims" / "scoop.cmd";
        if (std::filesystem::exists(p)) return p.string();
    }
#endif
    return "";
}

std::string find_choco_exe() {
#ifdef _WIN32
    const std::filesystem::path p = "C:\\ProgramData\\chocolatey\\bin\\choco.exe";
    if (std::filesystem::exists(p)) return p.string();
#endif
    return "";
}

std::string parse_json_str_at(const std::string& s, std::size_t& pos) {
    std::string out;
    if (pos >= s.size() || s[pos] != '"') return out;
    ++pos;
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < s.size()) {
            char e = s[pos++];
            switch (e) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'n':  out.push_back(' '); break;
                case 'r':  break;
                case 't':  out.push_back(' '); break;
                default:   out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

bool scoop_available() {
    return !find_scoop_exe().empty();
}

bool choco_available() {
    return !find_choco_exe().empty();
}

std::vector<PackageSourceInfo> detect_package_sources() {
    std::vector<PackageSourceInfo> out;

#ifdef _WIN32
    {
        PackageSourceInfo w;
        w.name = "winget";
        w.path = find_winget_exe();
        w.available = std::filesystem::exists(w.path);
        w.note = "Primary Windows source (GUI & system apps)";
        out.push_back(std::move(w));
    }
    {
        PackageSourceInfo s;
        s.name = "scoop";
        s.path = find_scoop_exe();
        s.available = !s.path.empty();
        s.note = "Portable/CLI developer tools (no admin needed)";
        out.push_back(std::move(s));
    }
    {
        PackageSourceInfo c;
        c.name = "choco";
        c.path = find_choco_exe();
        c.available = !c.path.empty();
        c.note = "Fallback Windows package manager";
        out.push_back(std::move(c));
    }
#elif defined(__APPLE__)
    for (const auto& [name, path, note] : std::vector<std::tuple<const char*, const char*, const char*>>{
             {"brew", "/opt/homebrew/bin/brew", "Primary macOS package manager (Apple Silicon)"},
             {"brew-intel", "/usr/local/bin/brew", "macOS package manager (Intel)"}}) {
        PackageSourceInfo info;
        info.name = name;
        info.path = path;
        info.available = std::filesystem::exists(path);
        info.note = note;
        out.push_back(std::move(info));
    }
#else
    for (const auto& [name, path, note] : std::vector<std::tuple<const char*, const char*, const char*>>{
             {"apt", "/usr/bin/apt", "Debian/Ubuntu package manager"},
             {"dnf", "/usr/bin/dnf", "Fedora/RHEL package manager"},
             {"pacman", "/usr/bin/pacman", "Arch Linux package manager"},
             {"flatpak", "/usr/bin/flatpak", "Sandboxed Linux desktop apps"}}) {
        PackageSourceInfo info;
        info.name = name;
        info.path = path;
        info.available = std::filesystem::exists(path);
        info.note = note;
        out.push_back(std::move(info));
    }
#endif
    {
        PackageSourceInfo g;
        g.name = "github";
        g.path = "https://api.github.com";
        g.available = true;
        g.note = "Online fallback search via native HTTP/2";
        out.push_back(std::move(g));
    }
    return out;
}

std::vector<SourceSearchHit> parse_scoop_search(const std::string& output) {
    const std::string clean = strip_ansi(output);
    std::istringstream iss(clean);
    std::string line;
    bool in_table = false;
    std::vector<SourceSearchHit> out;
    while (std::getline(iss, line)) {
        const std::string t = trim_copy(line);
        if (t.empty()) continue;
        if (t.rfind("----", 0) == 0) {
            in_table = true;
            continue;
        }
        if (!in_table) continue;
        std::istringstream ls(t);
        std::string name, version;
        if (ls >> name >> version) {
            SourceSearchHit hit;
            hit.source = "scoop";
            hit.name = name;
            hit.id = name;
            hit.version = version;
            out.push_back(std::move(hit));
        }
    }
    return out;
}

bool is_safe_scoop_token(const std::string& s, bool allow_spaces) {
    if (s.empty() || s.size() > 128) return false;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '/' || c == '+') continue;
        if (allow_spaces && c == ' ') continue;
        return false;
    }
    return true;
}

std::vector<SourceSearchHit> scoop_search(const std::string& query) {
    const std::string exe = find_scoop_exe();
    if (exe.empty() || !is_safe_scoop_token(query, true)) return {};
    const auto r = run_process("cmd.exe", {"/C", exe, "search", query}, 30000);
    if (!r.launched) return {};
    return parse_scoop_search(r.stdout_text);
}

ProcessResult scoop_install(const std::string& pkg) {
    const std::string exe = find_scoop_exe();
    if (exe.empty()) {
        ProcessResult r;
        r.error = "Scoop not installed";
        return r;
    }
    if (!is_safe_scoop_token(pkg, false)) {
        ProcessResult r;
        r.error = "Rejected unsafe Scoop package name: " + pkg;
        return r;
    }
    return run_process("cmd.exe", {"/C", exe, "install", pkg}, 300000);
}

ProcessResult scoop_uninstall(const std::string& pkg) {
    const std::string exe = find_scoop_exe();
    if (exe.empty()) {
        ProcessResult r;
        r.error = "Scoop not installed";
        return r;
    }
    if (!is_safe_scoop_token(pkg, false)) {
        ProcessResult r;
        r.error = "Rejected unsafe Scoop package name: " + pkg;
        return r;
    }
    return run_process("cmd.exe", {"/C", exe, "uninstall", pkg}, 180000);
}

std::vector<SourceSearchHit> choco_search(const std::string& query) {
    const std::string exe = find_choco_exe();
    if (exe.empty()) return {};
    const auto r = run_process(exe, {"search", query, "--limit-output"}, 30000);
    if (!r.launched) return {};
    std::vector<SourceSearchHit> out;
    std::istringstream iss(strip_ansi(r.stdout_text));
    std::string line;
    while (std::getline(iss, line)) {
        const auto bar = line.find('|');
        if (bar == std::string::npos) continue;
        SourceSearchHit h;
        h.source = "choco";
        h.name = trim_copy(line.substr(0, bar));
        h.id = h.name;
        h.version = trim_copy(line.substr(bar + 1));
        if (!h.id.empty()) out.push_back(std::move(h));
    }
    return out;
}

ProcessResult choco_install(const std::string& pkg) {
    const std::string exe = find_choco_exe();
    if (exe.empty()) {
        ProcessResult r;
        r.error = "Chocolatey not installed";
        return r;
    }
    return run_process(exe, {"install", pkg, "-y"}, 300000);
}

ProcessResult choco_uninstall(const std::string& pkg) {
    const std::string exe = find_choco_exe();
    if (exe.empty()) {
        ProcessResult r;
        r.error = "Chocolatey not installed";
        return r;
    }
    return run_process(exe, {"uninstall", pkg, "-y"}, 180000);
}

std::vector<SourceSearchHit> parse_github_search_json(const std::string& json) {
    std::vector<SourceSearchHit> out;
    const std::string needle = "\"full_name\"";
    std::size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos && out.size() < 8) {
        auto colon = json.find(':', pos + needle.size());
        if (colon == std::string::npos) break;
        auto q = json.find('"', colon + 1);
        if (q == std::string::npos) break;
        const std::string full_name = parse_json_str_at(json, q);
        if (!full_name.empty()) {
            SourceSearchHit h;
            h.source = "github";
            h.name = full_name;
            h.id = full_name;
            h.version = "release";
            h.extra = "https://github.com/" + full_name + "/releases";
            out.push_back(std::move(h));
        }
        pos = q;
    }
    return out;
}

std::vector<SourceSearchHit> github_search(const std::string& query) {
    scout::HttpRequestOptions opts;
    opts.timeout_ms = 12000;
    opts.extra_headers.emplace_back("Accept: application/vnd.github+json");
    const std::string url =
        "https://api.github.com/search/repositories?q=" + url_encode(query) + "&per_page=8&sort=stars";
    const auto resp = scout::http_request(url, opts);
    if (!resp.ok()) return {};
    return parse_github_search_json(resp.body);
}

int cmd_sources(int argc, char** argv) {
    (void)argc; (void)argv;
    std::cout << "IGRIS Package Sources:\n" << std::string(64, '-') << "\n";
    for (const auto& s : detect_package_sources()) {
        std::cout << "  " << (s.available ? "[OK]   " : "[MISS] ")
                  << std::setw(10) << std::left << s.name
                  << "  " << s.note << "\n";
        if (s.available && !s.path.empty()) {
            std::cout << "           " << s.path << "\n";
        }
    }
    return 0;
}

} // namespace igris::pm
