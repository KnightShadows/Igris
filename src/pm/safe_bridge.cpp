#include "safe_bridge.hpp"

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
    return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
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
    return entry_path.find("..") == std::string::npos;
}

std::string sanitize_filename(const std::string& input) {
    if (const auto& a = api(); a.loaded) {
        char buf[512]{};
        if (a.sanitize_filename(input.c_str(), buf, sizeof(buf)) != 0) {
            return std::string(buf);
        }
    }
    return input;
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
