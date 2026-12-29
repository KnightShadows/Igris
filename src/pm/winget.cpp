#include "winget.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::size_t utf8_byte_offset(const std::string& s, std::size_t cp_index) {
    std::size_t cp = 0;
    std::size_t i = 0;
    while (i < s.size() && cp < cp_index) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) i += 1;
        else if ((c & 0xE0) == 0xC0) i += 2;
        else if ((c & 0xF0) == 0xE0) i += 3;
        else if ((c & 0xF8) == 0xF0) i += 4;
        else i += 1;
        ++cp;
    }
    return std::min(i, s.size());
}

std::string slice_col(const std::string& line, std::size_t start_cp, std::size_t end_cp) {
    const std::size_t start = utf8_byte_offset(line, start_cp);
    if (start >= line.size()) return "";
    const std::size_t end = (end_cp == std::string::npos) ? line.size() : utf8_byte_offset(line, end_cp);
    const std::size_t len = (end > start) ? (end - start) : 0;
    return trim(line.substr(start, len));
}

bool is_separator_line(const std::string& line) {
    if (line.size() < 10) return false;
    int dashes = 0;
    for (char c : line) {
        if (c == '-') ++dashes;
        else if (!std::isspace(static_cast<unsigned char>(c))) return false;
    }
    return dashes >= 10;
}

} // namespace

std::string find_winget_exe() {
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA")) {
        const std::filesystem::path p =
            std::filesystem::path(local) / "Microsoft" / "WindowsApps" / "winget.exe";
        if (std::filesystem::exists(p)) return p.string();
    }
#endif
    return "winget.exe";
}

std::vector<WingetEntry> parse_winget_table(const std::string& raw_output) {
    const std::string clean = strip_ansi(raw_output);
    std::istringstream iss(clean);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(iss, line)) {
        lines.push_back(line);
    }

    int sep_idx = -1;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (is_separator_line(lines[i])) {
            sep_idx = static_cast<int>(i);
            break;
        }
    }
    if (sep_idx <= 0) return {};

    const std::string& hdr = lines[static_cast<std::size_t>(sep_idx - 1)];
    const std::size_t col_id = hdr.find("Id");
    const std::size_t col_ver = hdr.find("Version");
    const std::size_t col_avail = hdr.find("Available");
    const std::size_t col_src = hdr.find("Source");
    if (col_id == std::string::npos) return {};

    auto next_pos = [&](std::size_t from) -> std::size_t {
        std::size_t best = std::string::npos;
        for (std::size_t p : {col_ver, col_avail, col_src}) {
            if (p != std::string::npos && p > from && (best == std::string::npos || p < best)) {
                best = p;
            }
        }
        return best;
    };

    const std::size_t id_end = next_pos(col_id);
    const std::size_t ver_end = (col_ver != std::string::npos) ? next_pos(col_ver) : std::string::npos;
    const std::size_t avail_end = (col_avail != std::string::npos) ? next_pos(col_avail) : std::string::npos;

    std::vector<WingetEntry> out;
    for (std::size_t i = static_cast<std::size_t>(sep_idx + 1); i < lines.size(); ++i) {
        const std::string& row = lines[i];
        if (trim(row).empty()) continue;
        // Stop at footer summaries like "5 upgrades available."
        if (utf8_byte_offset(row, col_id) >= row.size()) continue;

        WingetEntry e;
        e.name = slice_col(row, 0, col_id);
        e.id = slice_col(row, col_id, id_end);
        if (e.id.empty() || e.id.find(' ') != std::string::npos) continue;

        if (col_ver != std::string::npos) e.version = slice_col(row, col_ver, ver_end);
        if (col_avail != std::string::npos) e.available_version = slice_col(row, col_avail, avail_end);
        if (col_src != std::string::npos) e.source = slice_col(row, col_src, std::string::npos);
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<WingetEntry> winget_search(const std::string& query, std::string& out_error) {
    out_error.clear();
    // Use --source winget to skip slow msstore catalog latency.
    const auto r = run_process(find_winget_exe(),
                               {"search", query, "--source", "winget",
                                "--accept-source-agreements", "--disable-interactivity"},
                               45000);
    if (!r.launched) {
        out_error = r.error;
        return {};
    }
    auto entries = parse_winget_table(r.stdout_text);
    if (entries.empty() && r.exit_code != 0) {
        out_error = trim(strip_ansi(r.stderr_text.empty() ? r.stdout_text : r.stderr_text));
    }
    return entries;
}

std::vector<WingetEntry> winget_list(std::string& out_error) {
    out_error.clear();
    const auto r = run_process(find_winget_exe(),
                               {"list", "--source", "winget",
                                "--accept-source-agreements", "--disable-interactivity"},
                               45000);
    if (!r.launched) {
        out_error = r.error;
        return {};
    }
    return parse_winget_table(r.stdout_text);
}

std::vector<WingetEntry> winget_outdated(std::string& out_error) {
    out_error.clear();
    const auto r = run_process(find_winget_exe(),
                               {"upgrade", "--source", "winget",
                                "--accept-source-agreements", "--disable-interactivity"},
                               45000);
    if (!r.launched) {
        out_error = r.error;
        return {};
    }
    return parse_winget_table(r.stdout_text);
}

std::string winget_info(const std::string& package_id, bool& ok) {
    ok = false;
    const auto r = run_process(find_winget_exe(),
                               {"show", "--id", package_id, "-e", "--accept-source-agreements", "--disable-interactivity"},
                               30000);
    if (!r.launched) return r.error;
    ok = (r.exit_code == 0);
    return strip_ansi(r.stdout_text.empty() ? r.stderr_text : r.stdout_text);
}

ProcessResult winget_install(const std::string& package_id, const std::string& version) {
    std::vector<std::string> args = {
        "install", "--id", package_id, "-e",
        "--accept-source-agreements", "--accept-package-agreements", "--disable-interactivity"
    };
    if (!version.empty()) {
        args.emplace_back("--version");
        args.emplace_back(version);
    }
    return run_process(find_winget_exe(), args, 300000);
}

ProcessResult winget_uninstall(const std::string& package_id) {
    return run_process(find_winget_exe(),
                       {"uninstall", "--id", package_id, "-e", "--disable-interactivity"},
                       180000);
}

ProcessResult winget_upgrade(const std::string& package_id) {
    return run_process(find_winget_exe(),
                       {"upgrade", "--id", package_id, "-e",
                        "--accept-source-agreements", "--accept-package-agreements", "--disable-interactivity"},
                       300000);
}

ProcessResult winget_upgrade_all() {
    return run_process(find_winget_exe(),
                       {"upgrade", "--all",
                        "--accept-source-agreements", "--accept-package-agreements", "--disable-interactivity"},
                       600000);
}

} // namespace igris::pm
