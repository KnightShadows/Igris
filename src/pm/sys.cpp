#include "sys.hpp"
#include "process.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace igris::pm {

namespace {

std::string to_low(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool is_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

void print_filtered_lines(const std::string& text, const std::string& filter, bool keep_first_lines = false) {
    const std::string f = to_low(filter);
    std::istringstream iss(strip_ansi(text));
    std::string line;
    int idx = 0;
    while (std::getline(iss, line)) {
        if (f.empty() || (keep_first_lines && idx < 3) || to_low(line).find(f) != std::string::npos) {
            std::cout << line << "\n";
        }
        ++idx;
    }
}

int sys_info() {
    std::cout << "IGRIS System Info\n" << std::string(44, '-') << "\n";
#ifdef _WIN32
    char host[256]{};
    DWORD host_len = sizeof(host);
    GetComputerNameA(host, &host_len);
    std::cout << "  Hostname     : " << host << "\n";
    std::cout << "  OS           : Windows (x64)\n";
    std::cout << "  CPU threads  : " << std::thread::hardware_concurrency() << "\n";

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        const double total_gb = static_cast<double>(ms.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
        const double free_gb = static_cast<double>(ms.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
        std::cout << std::fixed << std::setprecision(1)
                  << "  RAM          : " << free_gb << " GB free / " << total_gb
                  << " GB total (" << ms.dwMemoryLoad << "% used)\n";
    }
    const ULONGLONG up_sec = GetTickCount64() / 1000;
    const ULONGLONG hrs = up_sec / 3600;
    const ULONGLONG mins = (up_sec % 3600) / 60;
    std::cout << "  Uptime       : " << hrs << "h " << mins << "m\n";
    std::cout << "  Admin        : " << (is_process_admin() ? "Yes" : "No") << "\n";
#else
    std::cout << "  CPU threads  : " << std::thread::hardware_concurrency() << "\n";
    std::cout << "  OS           : POSIX\n";
#endif
    return 0;
}

int sys_disk() {
    std::cout << "Disk Drives\n" << std::string(44, '-') << "\n";
#ifdef _WIN32
    char drives[256]{};
    const DWORD n = GetLogicalDriveStringsA(sizeof(drives) - 1, drives);
    for (DWORD i = 0; i < n; ) {
        const std::string root = &drives[i];
        i += static_cast<DWORD>(root.size() + 1);
        ULARGE_INTEGER free_avail{}, total{}, total_free{};
        if (GetDiskFreeSpaceExA(root.c_str(), &free_avail, &total, &total_free) && total.QuadPart > 0) {
            const double tot_gb = static_cast<double>(total.QuadPart) / (1024.0 * 1024.0 * 1024.0);
            const double free_gb = static_cast<double>(free_avail.QuadPart) / (1024.0 * 1024.0 * 1024.0);
            const double pct_used = (1.0 - (free_gb / tot_gb)) * 100.0;
            std::cout << "  " << std::left << std::setw(6) << root
                      << std::fixed << std::setprecision(1)
                      << std::setw(8) << free_gb << " GB free / "
                      << std::setw(8) << tot_gb << " GB total ("
                      << std::setprecision(0) << pct_used << "% used)\n";
        }
    }
#endif
    return 0;
}

int sys_clean(bool dry_run) {
#ifdef _WIN32
    const char* temp = std::getenv("TEMP");
    if (!temp) {
        std::cerr << "Error: TEMP environment variable not set.\n";
        return 1;
    }
    const std::filesystem::path dir = temp;
    std::uintmax_t bytes_freed = 0;
    std::size_t items_removed = 0;
    std::size_t items_skipped = 0;

    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        std::error_code sz_ec;
        std::uintmax_t sz = 0;
        if (entry.is_regular_file(sz_ec)) {
            sz = entry.file_size(sz_ec);
        } else if (entry.is_directory(sz_ec)) {
            std::error_code rec_ec;
            for (const auto& sub_entry : std::filesystem::recursive_directory_iterator(entry.path(), rec_ec)) {
                std::error_code f_ec;
                if (sub_entry.is_regular_file(f_ec)) {
                    sz += sub_entry.file_size(f_ec);
                }
            }
        }
        if (dry_run) {
            bytes_freed += sz;
            ++items_removed;
        } else {
            std::error_code rm_ec;
            if (entry.is_directory(sz_ec)) {
                std::filesystem::remove_all(entry.path(), rm_ec);
            } else {
                std::filesystem::remove(entry.path(), rm_ec);
            }
            if (!rm_ec) {
                bytes_freed += sz;
                ++items_removed;
            } else {
                ++items_skipped;
            }
        }
    }
    const double mb = static_cast<double>(bytes_freed) / (1024.0 * 1024.0);
    std::cout << (dry_run ? "[DRY-RUN] " : "[OK] ")
              << (dry_run ? "Would clean " : "Cleaned ")
              << items_removed << " item(s) ("
              << std::fixed << std::setprecision(1) << mb << " MB)";
    if (items_skipped > 0) std::cout << ", skipped " << items_skipped << " in-use item(s)";
    std::cout << " in " << dir.string() << "\n";
    return 0;
#else
    (void)dry_run;
    std::cerr << "Error: sys clean currently targets Windows %TEMP%.\n";
    return 1;
#endif
}

} // namespace

int cmd_sys(int argc, char** argv) {
    const std::string sub = (argc >= 3) ? argv[2] : "info";
    const std::string arg = (argc >= 4) ? argv[3] : "";

    if (sub == "info") return sys_info();
    if (sub == "disk") return sys_disk();
    if (sub == "clean") {
        bool dry_run = false;
        bool yes = false;
        for (int i = 3; i < argc; ++i) {
            const std::string f = argv[i];
            if (f == "--dry-run") dry_run = true;
            else if (f == "-y" || f == "--yes") yes = true;
        }
        if (!dry_run && !yes) {
            std::cout << "Clean stale files in %TEMP%? [y/N]: " << std::flush;
            std::string ans;
            std::getline(std::cin, ans);
            if (ans.empty() || (ans[0] != 'y' && ans[0] != 'Y')) {
                std::cout << "Cancelled.\n";
                return 0;
            }
        }
        return sys_clean(dry_run);
    }
    if (sub == "ports") {
        const auto pr = run_process("netstat", {"-ano"}, 15000);
        if (!pr.launched) { std::cerr << "Error: " << pr.error << "\n"; return 1; }
        print_filtered_lines(pr.stdout_text, arg.empty() ? "LISTENING" : arg, true);
        return pr.exit_code;
    }
    if (sub == "ps") {
        const auto pr = run_process("tasklist", {}, 15000);
        if (!pr.launched) { std::cerr << "Error: " << pr.error << "\n"; return 1; }
        print_filtered_lines(pr.stdout_text, arg, true);
        return pr.exit_code;
    }
    if (sub == "kill") {
        if (arg.empty()) {
            std::cerr << "Usage: igris sys kill <pid|image.exe>\n";
            return 1;
        }
        std::vector<std::string> args = {"/F"};
        if (is_digits(arg)) {
            args.emplace_back("/PID");
            args.push_back(arg);
        } else {
            args.emplace_back("/IM");
            args.push_back(arg);
        }
        const auto pr = run_process("taskkill", args, 15000);
        if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
        if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
        return pr.exit_code;
    }
    if (sub == "services") {
        const auto pr = run_process("sc", {"query", "state=", "all"}, 20000);
        if (!pr.launched) { std::cerr << "Error: " << pr.error << "\n"; return 1; }
        print_filtered_lines(pr.stdout_text, arg, false);
        return pr.exit_code;
    }
    if (sub == "ip") {
        const auto pr = run_process("ipconfig", {}, 10000);
        if (!pr.launched) { std::cerr << "Error: " << pr.error << "\n"; return 1; }
        std::cout << strip_ansi(pr.stdout_text);
        return pr.exit_code;
    }
    if (sub == "startup") {
#ifdef _WIN32
        auto dump_run_key = [](HKEY root, const char* label, const char* subkey) {
            std::cout << label << ":\n";
            HKEY hk = nullptr;
            if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &hk) != ERROR_SUCCESS) {
                std::cout << "  (unavailable)\n";
                return;
            }
            DWORD idx = 0;
            char name[256]{};
            BYTE data[1024]{};
            int count = 0;
            while (true) {
                DWORD name_len = sizeof(name) - 1;
                DWORD data_len = sizeof(data) - 1;
                DWORD type = 0;
                const LONG rc = RegEnumValueA(hk, idx++, name, &name_len, nullptr, &type, data, &data_len);
                if (rc != ERROR_SUCCESS) break;
                name[name_len] = '\0';
                data[data_len] = '\0';
                if (type == REG_SZ || type == REG_EXPAND_SZ) {
                    std::cout << "  " << std::setw(26) << std::left << name
                              << reinterpret_cast<const char*>(data) << "\n";
                    ++count;
                }
            }
            if (count == 0) std::cout << "  (none)\n";
            RegCloseKey(hk);
        };
        dump_run_key(HKEY_CURRENT_USER, "User Startup (HKCU)",
                     "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
        std::cout << "\n";
        dump_run_key(HKEY_LOCAL_MACHINE, "System Startup (HKLM)",
                     "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
        return 0;
#else
        std::cerr << "Error: sys startup is Windows-only.\n";
        return 1;
#endif
    }
    if (sub == "fw") {
#ifdef _WIN32
        const auto pr = run_process("netsh", {"advfirewall", "firewall", "show", "rule", "name=all"}, 25000);
        if (!pr.launched) { std::cerr << "Error: " << pr.error << "\n"; return 1; }
        print_filtered_lines(pr.stdout_text, arg.empty() ? "Rule Name:" : arg, false);
        return pr.exit_code;
#else
        std::cerr << "Error: sys fw is Windows-only.\n";
        return 1;
#endif
    }

    std::cerr << "Usage: igris sys <info|disk|ports [filter]|ps [filter]|kill <pid|name>|services [filter]|startup|fw [filter]|ip|clean [--dry-run]>\n";
    return 1;
}

} // namespace igris::pm
