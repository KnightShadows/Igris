#include "env.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace igris::pm {

namespace {

std::string expand_env_path(const std::string& item) {
#ifdef _WIN32
    char expanded[4096]{};
    const DWORD n = ExpandEnvironmentStringsA(item.c_str(), expanded, sizeof(expanded));
    return (n > 0 && n < sizeof(expanded)) ? std::string(expanded) : item;
#else
    return item;
#endif
}

std::string norm_key(const std::string& s) {
    std::string out = expand_env_path(s);
    while (!out.empty() && (out.back() == '\\' || out.back() == '/' || out.back() == ' ')) out.pop_back();
    for (char& c : out) {
        if (c == '/') c = '\\';
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string read_reg_env(
#ifdef _WIN32
    HKEY root,
#else
    int root,
#endif
    const char* subkey,
    const char* value_name) {
#ifdef _WIN32
    HKEY hk = nullptr;
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &hk) != ERROR_SUCCESS) return "";
    DWORD type = 0;
    DWORD sz = 0;
    if (RegQueryValueExA(hk, value_name, nullptr, &type, nullptr, &sz) != ERROR_SUCCESS || sz == 0) {
        RegCloseKey(hk);
        return "";
    }
    std::string buf(sz, '\0');
    if (RegQueryValueExA(hk, value_name, nullptr, &type,
                         reinterpret_cast<LPBYTE>(buf.data()), &sz) != ERROR_SUCCESS) {
        RegCloseKey(hk);
        return "";
    }
    RegCloseKey(hk);
    while (!buf.empty() && buf.back() == '\0') buf.pop_back();
    return buf;
#else
    (void)root; (void)subkey; (void)value_name;
    return "";
#endif
}

bool write_user_path(const std::string& new_path) {
#ifdef _WIN32
    HKEY hk = nullptr;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Environment", 0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS) {
        return false;
    }
    const LONG rc = RegSetValueExA(hk, "Path", 0, REG_EXPAND_SZ,
                                   reinterpret_cast<const BYTE*>(new_path.c_str()),
                                   static_cast<DWORD>(new_path.size() + 1));
    RegCloseKey(hk);
    if (rc != ERROR_SUCCESS) return false;
    DWORD_PTR res = 0;
    SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>("Environment"),
                        SMTO_ABORTIFHUNG, 2000, &res);
    return true;
#else
    (void)new_path;
    return false;
#endif
}

void print_path_section(const char* title, const std::string& val, int& broken_out, int& dup_out) {
    const auto entries = inspect_path_string(val);
    std::cout << title << " (" << entries.size() << " entries):\n";
    for (const auto& e : entries) {
        const char* tag = e.duplicate ? "[DUP]   " : (e.exists ? "[OK]    " : "[BROKEN]");
        if (!e.exists) ++broken_out;
        if (e.duplicate) ++dup_out;
        std::cout << "  " << tag << " " << e.entry << "\n";
    }
}

} // namespace

std::vector<PathEntryStatus> inspect_path_string(const std::string& path_value) {
    std::vector<PathEntryStatus> out;
    std::unordered_set<std::string> seen;
    std::size_t pos = 0;
    while (pos <= path_value.size()) {
        const auto semi = path_value.find(';', pos);
        std::string item = (semi == std::string::npos)
                               ? path_value.substr(pos)
                               : path_value.substr(pos, semi - pos);
        while (!item.empty() && item.front() == ' ') item.erase(item.begin());
        while (!item.empty() && item.back() == ' ') item.pop_back();
        if (!item.empty()) {
            PathEntryStatus st;
            st.entry = item;
            const std::string k = norm_key(item);
            st.duplicate = (seen.count(k) > 0);
            seen.insert(k);
#ifdef _WIN32
            char expanded[4096]{};
            const DWORD n = ExpandEnvironmentStringsA(item.c_str(), expanded, sizeof(expanded));
            const std::string real_path = (n > 0 && n < sizeof(expanded)) ? expanded : item;
            std::error_code ec;
            st.exists = std::filesystem::exists(real_path, ec);
#else
            st.exists = std::filesystem::exists(item);
#endif
            out.push_back(std::move(st));
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return out;
}

int cmd_env(int argc, char** argv) {
    const std::string sub = (argc >= 3) ? argv[2] : "path";

    if (sub == "path" || sub == "doctor") {
        int broken = 0, dups = 0;
#ifdef _WIN32
        const std::string user_path = read_reg_env(HKEY_CURRENT_USER, "Environment", "Path");
        const std::string sys_path = read_reg_env(
            HKEY_LOCAL_MACHINE,
            "SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment",
            "Path");
        print_path_section("User PATH", user_path, broken, dups);
        std::cout << "\n";
        print_path_section("System PATH", sys_path, broken, dups);
#else
        const char* env_p = std::getenv("PATH");
        print_path_section("PATH", env_p ? env_p : "", broken, dups);
#endif
        if (sub == "doctor") {
            std::cout << "\nSummary: " << broken << " broken, " << dups << " duplicate entry/entries.\n";
        }
        return 0;
    }

    if (sub == "get" && argc >= 4) {
        const char* v = std::getenv(argv[3]);
        if (!v) {
            std::cerr << "Environment variable not set: " << argv[3] << "\n";
            return 1;
        }
        std::cout << v << "\n";
        return 0;
    }

    if (sub == "add-path" && argc >= 4) {
#ifndef _WIN32
        std::cerr << "Error: persistent PATH editing is currently Windows-only.\n";
        return 1;
#else
        const std::string dir = argv[3];
        if (dir.find(';') != std::string::npos) {
            std::cerr << "Error: directory path must not contain ';'\n";
            return 1;
        }
        bool dry_run = false;
        for (int i = 4; i < argc; ++i) {
            if (std::string(argv[i]) == "--dry-run") dry_run = true;
        }
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            std::cerr << "Error: directory does not exist: " << dir << "\n";
            return 1;
        }
        const std::string current = read_reg_env(HKEY_CURRENT_USER, "Environment", "Path");
        const std::string key = norm_key(dir);
        for (const auto& e : inspect_path_string(current)) {
            if (norm_key(e.entry) == key) {
                std::cout << "[OK] Already in User PATH: " << dir << "\n";
                return 0;
            }
        }
        const std::string updated = current.empty() ? dir : (current + ";" + dir);
        if (dry_run) {
            std::cout << "[DRY-RUN] Would append to User PATH:\n  + " << dir << "\n";
            return 0;
        }
        if (!write_user_path(updated)) {
            std::cerr << "Error: failed to update HKCU\\Environment\\Path\n";
            return 1;
        }
        std::cout << "[OK] Added to User PATH: " << dir << "\n";
        return 0;
#endif
    }

    if (sub == "clean") {
#ifndef _WIN32
        std::cerr << "Error: persistent PATH cleanup is currently Windows-only.\n";
        return 1;
#else
        bool dry_run = false;
        bool yes = false;
        for (int i = 3; i < argc; ++i) {
            const std::string f = argv[i];
            if (f == "--dry-run") dry_run = true;
            else if (f == "-y" || f == "--yes") yes = true;
        }
        const std::string current = read_reg_env(HKEY_CURRENT_USER, "Environment", "Path");
        const auto entries = inspect_path_string(current);
        std::string rebuilt;
        int removed = 0;
        for (const auto& e : entries) {
            if (!e.exists || e.duplicate) {
                std::cout << (dry_run ? "[DRY-RUN REMOVE] " : "[REMOVED] ")
                          << (e.duplicate ? "(dup) " : "(broken) ") << e.entry << "\n";
                ++removed;
            } else {
                if (!rebuilt.empty()) rebuilt.push_back(';');
                rebuilt.append(e.entry);
            }
        }
        if (removed == 0) {
            std::cout << "[OK] User PATH is already clean.\n";
            return 0;
        }
        if (dry_run) {
            std::cout << "\n[DRY-RUN] Would remove " << removed << " broken/duplicate User PATH entries.\n";
            return 0;
        }
        if (!yes) {
            std::cout << "\nRemove " << removed << " entries from User PATH? (backup will be saved) [y/N]: " << std::flush;
            std::string ans;
            std::getline(std::cin, ans);
            if (ans.empty() || (ans[0] != 'y' && ans[0] != 'Y')) {
                std::cout << "Cancelled.\n";
                return 0;
            }
        }
        if (const char* up = std::getenv("USERPROFILE")) {
            const auto bk_dir = std::filesystem::path(up) / ".igris";
            std::error_code ec;
            std::filesystem::create_directories(bk_dir, ec);
            const auto bk = bk_dir / "path_backup.txt";
            std::ofstream fout(bk, std::ios::trunc);
            if (fout) fout << current;
            std::cout << "  Backup saved: " << bk.string() << "\n";
        }
        if (!write_user_path(rebuilt)) {
            std::cerr << "Error: failed to update HKCU\\Environment\\Path\n";
            return 1;
        }
        std::cout << "[OK] Removed " << removed << " broken/duplicate entries from User PATH.\n";
        return 0;
#endif
    }

    std::cerr << "Usage: igris env <path|doctor|clean [--dry-run]|get <NAME>|add-path <dir> [--dry-run]>\n";
    return 1;
}

} // namespace igris::pm
