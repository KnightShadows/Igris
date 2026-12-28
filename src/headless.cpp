#include "headless.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace scout {

namespace {

std::string to_lower_copy(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string sanitize_url(const std::string& url) {
    std::string out;
    out.reserve(url.size());
    for (char c : url) {
        if (c == '"' || c == '\r' || c == '\n' || c == '`') continue;
        out.push_back(c);
    }
    return out;
}

#ifdef _WIN32
HeadlessResult run_process_capture(const std::string& engine_path,
                                   const std::string& engine_kind,
                                   const std::string& cmdline,
                                   int timeout_ms) {
    HeadlessResult res;
    res.engine_path = engine_path;
    res.engine_kind = engine_kind;
    const auto t0 = std::chrono::steady_clock::now();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr;
    HANDLE h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) {
        res.error = "Failed to create pipe for " + engine_kind;
        return res;
    }
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE h_nul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = h_write;
    si.hStdError = (h_nul != INVALID_HANDLE_VALUE) ? h_nul : h_write;

    PROCESS_INFORMATION pi{};
    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');

    const BOOL ok = CreateProcessA(
        nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(h_write);
    if (h_nul != INVALID_HANDLE_VALUE) CloseHandle(h_nul);

    if (!ok) {
        CloseHandle(h_read);
        res.error = "Failed to launch " + engine_kind;
        return res;
    }

    constexpr std::size_t kMaxDom = 4 * 1024 * 1024;
    std::vector<char> buf(32 * 1024);
    res.html.reserve(64 * 1024);
    const auto deadline = t0 + std::chrono::milliseconds(timeout_ms);

    while (res.html.size() < kMaxDom) {
        if (std::chrono::steady_clock::now() > deadline) {
            TerminateProcess(pi.hProcess, 0);
            break;
        }
        DWORD avail = 0;
        if (!PeekNamedPipe(h_read, nullptr, 0, nullptr, &avail, nullptr)) {
            break;
        }
        if (avail == 0) {
            if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
                DWORD got = 0;
                while (res.html.size() < kMaxDom &&
                       ReadFile(h_read, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr) && got > 0) {
                    res.html.append(buf.data(), got);
                }
                break;
            }
            continue;
        }
        const DWORD to_read = static_cast<DWORD>(std::min<std::size_t>(avail, buf.size()));
        DWORD got = 0;
        if (!ReadFile(h_read, buf.data(), to_read, &got, nullptr) || got == 0) break;
        res.html.append(buf.data(), got);
    }

    WaitForSingleObject(pi.hProcess, 1000);
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(h_read);

    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (res.html.empty()) {
        res.error = engine_kind + " returned empty DOM (timeout or blocked).";
        return res;
    }
    res.ok = true;
    return res;
}
#endif

} // namespace

std::string find_obscura_binary() {
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) {
        const std::string local = std::string(up) + "\\.igris\\bin\\obscura.exe";
        if (std::filesystem::exists(local)) return local;
    }
    if (std::filesystem::exists("obscura.exe")) return "obscura.exe";
    if (std::filesystem::exists("bin\\obscura.exe")) return "bin\\obscura.exe";
#else
    if (const char* home = std::getenv("HOME")) {
        const std::string local = std::string(home) + "/.igris/bin/obscura";
        if (std::filesystem::exists(local)) return local;
    }
    if (std::filesystem::exists("/usr/local/bin/obscura")) return "/usr/local/bin/obscura";
    if (std::filesystem::exists("/usr/bin/obscura")) return "/usr/bin/obscura";
#endif
    return "";
}

std::string find_headless_browser() {
#ifdef _WIN32
    static constexpr std::array<const char*, 6> kCandidates = {
        "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe",
        "C:\\Program Files (x86)\\Google\\Chrome\\Application\\chrome.exe",
        "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
        "C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe",
        "C:\\Program Files\\BraveSoftware\\Brave-Browser\\Application\\brave.exe",
        "C:\\Program Files\\Chromium\\Application\\chrome.exe"
    };
#elif defined(__APPLE__)
    static constexpr std::array<const char*, 4> kCandidates = {
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
        "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
        "/Applications/Brave Browser.app/Contents/MacOS/Brave Browser",
        "/Applications/Chromium.app/Contents/MacOS/Chromium"
    };
#else
    static constexpr std::array<const char*, 6> kCandidates = {
        "/usr/bin/google-chrome",
        "/usr/bin/google-chrome-stable",
        "/usr/bin/chromium",
        "/usr/bin/chromium-browser",
        "/usr/bin/microsoft-edge",
        "/usr/bin/brave-browser"
    };
#endif
    for (const char* path : kCandidates) {
        if (std::filesystem::exists(path)) {
            return std::string(path);
        }
    }
    return "";
}

std::string headless_engine_name() {
    if (!find_obscura_binary().empty()) return "obscura";
    if (!find_headless_browser().empty()) return "chromium";
    return "none";
}

bool looks_like_js_spa(std::string_view html, std::size_t visible_lines) {
    if (visible_lines > 12) return false;
    const std::string low = to_lower_copy(html.substr(0, std::min<std::size_t>(html.size(), 65536)));
    if (low.find("enable javascript") != std::string::npos ||
        low.find("you need to enable javascript") != std::string::npos ||
        low.find("javascript is required") != std::string::npos ||
        low.find("please turn on javascript") != std::string::npos) {
        return true;
    }
    const bool has_root =
        low.find("id=\"root\"") != std::string::npos ||
        low.find("id=\"app\"") != std::string::npos ||
        low.find("id=\"__next\"") != std::string::npos ||
        low.find("id=\"__nuxt\"") != std::string::npos ||
        low.find("data-reactroot") != std::string::npos;
    return has_root && visible_lines < 6;
}

HeadlessResult fetch_with_headless(const std::string& url, int timeout_ms) {
    const std::string safe_url = sanitize_url(url);
    if (safe_url.empty() ||
        (safe_url.rfind("http://", 0) != 0 && safe_url.rfind("https://", 0) != 0)) {
        HeadlessResult err;
        err.error = "Headless JS engine only supports http/https URLs.";
        return err;
    }

#ifdef _WIN32
    // 1. Prefer Obscura (lightweight Rust + V8 headless browser engine)
    const std::string obscura = find_obscura_binary();
    if (!obscura.empty()) {
        const int timeout_sec = std::max(5, timeout_ms / 1000);
        const std::string cmd = "\"" + obscura + "\" fetch \"" + safe_url +
            "\" --dump html --timeout " + std::to_string(timeout_sec);
        HeadlessResult res = run_process_capture(obscura, "obscura", cmd, timeout_ms + 3000);
        if (res.ok) return res;
    }

    // 2. Fallback to installed Chromium / Edge
    const std::string browser = find_headless_browser();
    if (!browser.empty()) {
        const std::string cmd = "\"" + browser +
            "\" --headless=new --disable-gpu --no-first-run --no-default-browser-check"
            " --disable-extensions --disable-sync --mute-audio --virtual-time-budget=6000"
            " --dump-dom \"" + safe_url + "\"";
        return run_process_capture(browser, "chromium", cmd, timeout_ms);
    }

    HeadlessResult err;
    err.error = "No Obscura or Chromium/Edge binary found for headless JS rendering.";
    return err;
#else
    (void)timeout_ms;
    HeadlessResult err;
    err.error = "Headless browser pipe currently implemented for Windows.";
    return err;
#endif
}

} // namespace scout
