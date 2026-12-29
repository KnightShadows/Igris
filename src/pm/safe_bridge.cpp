#include "safe_bridge.hpp"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace igris::safe {

namespace {

using ValidateUrlFn = int (*)(const char*);
using DetectInstallerFn = int (*)(const char*, char*, std::size_t);
using CheckZipPathFn = int (*)(const char*);
using SanitizeFilenameFn = int (*)(const char*, char*, std::size_t);
using Sha256FileFn = int (*)(const char*, char*, std::size_t);

struct SafeApi {
    bool loaded = false;
    ValidateUrlFn validate_url = nullptr;
    DetectInstallerFn detect_installer = nullptr;
    CheckZipPathFn check_zip_path = nullptr;
    SanitizeFilenameFn sanitize_filename = nullptr;
    Sha256FileFn sha256_file = nullptr;

    SafeApi() {
#ifdef _WIN32
        auto try_load = [&](const std::filesystem::path& p) -> HMODULE {
            if (!std::filesystem::exists(p)) return nullptr;
            return LoadLibraryA(p.string().c_str());
        };
        HMODULE mod = nullptr;
        char exe_buf[MAX_PATH]{};
        if (GetModuleFileNameA(nullptr, exe_buf, MAX_PATH) > 0) {
            mod = try_load(std::filesystem::path(exe_buf).parent_path() / "igris_safe.dll");
        }
        if (!mod) mod = try_load("igris_safe.dll");
        if (!mod) mod = try_load("igris-safe/target/release/igris_safe.dll");
        if (!mod) {
            if (const char* up = std::getenv("USERPROFILE")) {
                mod = try_load(std::filesystem::path(up) / ".igris" / "bin" / "igris_safe.dll");
            }
        }
        if (!mod) return;

        validate_url = reinterpret_cast<ValidateUrlFn>(GetProcAddress(mod, "igris_safe_validate_url"));
        detect_installer = reinterpret_cast<DetectInstallerFn>(GetProcAddress(mod, "igris_safe_detect_installer"));
        check_zip_path = reinterpret_cast<CheckZipPathFn>(GetProcAddress(mod, "igris_safe_check_zip_path"));
        sanitize_filename = reinterpret_cast<SanitizeFilenameFn>(GetProcAddress(mod, "igris_safe_sanitize_filename"));
        sha256_file = reinterpret_cast<Sha256FileFn>(GetProcAddress(mod, "igris_safe_sha256_file"));
        loaded = (validate_url && detect_installer && check_zip_path && sanitize_filename && sha256_file);
#else
        const char* lib_name =
#ifdef __APPLE__
            "libigris_safe.dylib";
#else
            "libigris_safe.so";
#endif
        void* mod = nullptr;
        auto try_dlopen = [&](const std::filesystem::path& p) -> void* {
            if (!std::filesystem::exists(p)) return nullptr;
            return dlopen(p.string().c_str(), RTLD_NOW);
        };
        if (const char* home = std::getenv("HOME")) {
            mod = try_dlopen(std::filesystem::path(home) / ".igris" / "bin" / lib_name);
        }
        if (!mod) mod = try_dlopen(lib_name);
        if (!mod) mod = try_dlopen(std::filesystem::path("igris-safe/target/release") / lib_name);
        if (!mod) mod = dlopen(lib_name, RTLD_NOW);
        if (!mod) return;

        validate_url = reinterpret_cast<ValidateUrlFn>(dlsym(mod, "igris_safe_validate_url"));
        detect_installer = reinterpret_cast<DetectInstallerFn>(dlsym(mod, "igris_safe_detect_installer"));
        check_zip_path = reinterpret_cast<CheckZipPathFn>(dlsym(mod, "igris_safe_check_zip_path"));
        sanitize_filename = reinterpret_cast<SanitizeFilenameFn>(dlsym(mod, "igris_safe_sanitize_filename"));
        sha256_file = reinterpret_cast<Sha256FileFn>(dlsym(mod, "igris_safe_sha256_file"));
        loaded = (validate_url && detect_installer && check_zip_path && sanitize_filename && sha256_file);
#endif
    }
};

const SafeApi& api() {
    static const SafeApi instance;
    return instance;
}

} // namespace

bool is_available() {
    return api().loaded;
}

bool validate_url(const std::string& url) {
    if (const auto& a = api(); a.loaded) {
        return a.validate_url(url.c_str()) != 0;
    }
    // Fail-closed C++ fallback mirroring Rust guards::validate_url
    std::size_t start = 0;
    while (start < url.size() && std::isspace(static_cast<unsigned char>(url[start]))) ++start;
    std::size_t end = url.size();
    while (end > start && std::isspace(static_cast<unsigned char>(url[end - 1]))) --end;
    const std::string t = url.substr(start, end - start);
    if (t.empty() || t.size() > 4096) return false;
    std::string low = t;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::size_t scheme_len = 0;
    if (low.rfind("https://", 0) == 0) scheme_len = 8;
    else if (low.rfind("http://", 0) == 0) scheme_len = 7;
    else return false;
    for (unsigned char b : t) {
        if (b <= 0x20 || b == 0x7f || b == '"' || b == '`' || b == '<' || b == '>') return false;
    }
    const std::string after = t.substr(scheme_len);
    const auto auth_end = after.find_first_of("/?#");
    const std::string auth = (auth_end == std::string::npos) ? after : after.substr(0, auth_end);
    if (auth.empty()) return false;
    const auto at = auth.rfind('@');
    const std::string hp = (at == std::string::npos) ? auth : auth.substr(at + 1);
    if (hp.empty()) return false;
    if (hp.front() == '[') return hp.find(']') != std::string::npos;
    const auto colon = hp.find(':');
    const std::string host = (colon == std::string::npos) ? hp : hp.substr(0, colon);
    return !host.empty();
}

std::string detect_installer(const std::string& input) {
    if (const auto& a = api(); a.loaded) {
        char buf[32]{};
        if (a.detect_installer(input.c_str(), buf, sizeof(buf)) != 0) {
            return std::string(buf);
        }
    }
    return "unknown";
}

bool is_safe_archive_path(const std::string& entry_path) {
    if (const auto& a = api(); a.loaded) {
        return a.check_zip_path(entry_path.c_str()) != 0;
    }
    // Strict C++ fallback mirroring Rust guards::is_safe_archive_path
    if (entry_path.empty() || entry_path.find('\0') != std::string::npos) return false;
    for (unsigned char b : entry_path) {
        if (b < 0x20) return false;
    }
    if (entry_path.front() == '/' || entry_path.front() == '\\' ||
        std::isspace(static_cast<unsigned char>(entry_path.front()))) {
        return false;
    }
    if (entry_path.size() >= 2 && std::isalpha(static_cast<unsigned char>(entry_path[0])) &&
        entry_path[1] == ':') {
        return false;
    }
    std::size_t pos = 0;
    while (pos <= entry_path.size()) {
        const auto sep = entry_path.find_first_of("/\\", pos);
        const std::string part = (sep == std::string::npos)
                                     ? entry_path.substr(pos)
                                     : entry_path.substr(pos, sep - pos);
        if (part == ".." || part.find(':') != std::string::npos) return false;
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    return true;
}

std::string sanitize_filename(const std::string& input) {
    if (const auto& a = api(); a.loaded) {
        char buf[512]{};
        if (a.sanitize_filename(input.c_str(), buf, sizeof(buf)) != 0) {
            return std::string(buf);
        }
    }
    // Safe C++ fallback mirroring Rust guards::sanitize_filename
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        const bool invalid = (c < 0x20) || c == '<' || c == '>' || c == ':' || c == '"' ||
                             c == '/' || c == '\\' || c == '|' || c == '?' || c == '*';
        out.push_back(invalid ? '_' : static_cast<char>(c));
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    if (out.empty()) return "download";
    const auto dot = out.find('.');
    std::string stem = (dot == std::string::npos) ? out : out.substr(0, dot);
    for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
        (stem.size() == 4 && (stem.rfind("COM", 0) == 0 || stem.rfind("LPT", 0) == 0) &&
         stem[3] >= '1' && stem[3] <= '9')) {
        return "_" + out;
    }
    return out;
}

bool sha256_file(const std::string& path, std::string& out_hex) {
    out_hex.clear();
    if (const auto& a = api(); a.loaded) {
        char buf[80]{};
        if (a.sha256_file(path.c_str(), buf, sizeof(buf)) != 0) {
            out_hex = buf;
            return true;
        }
    }
    return false;
}

} // namespace igris::safe
