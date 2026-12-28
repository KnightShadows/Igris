#include "process.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace igris::pm {

std::string quote_win_arg(const std::string& arg) {
    if (arg.empty()) return "\"\"";
    bool needs_quote = false;
    for (char c : arg) {
        if (c == ' ' || c == '\t' || c == '"' || c == '\n' || c == '\r') {
            needs_quote = true;
            break;
        }
    }
    if (!needs_quote) return arg;

    std::string out;
    out.reserve(arg.size() + 4);
    out.push_back('"');
    std::size_t backslashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++backslashes;
        } else if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            out.append(backslashes, '\\');
            out.push_back(c);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

std::string strip_ansi(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (input[i] == '\x1b' && i + 1 < input.size() && input[i + 1] == '[') {
            i += 2;
            while (i < input.size() && !(input[i] >= '@' && input[i] <= '~')) ++i;
            if (i < input.size()) ++i;
            continue;
        }
        if (input[i] == '\r') {
            // Preserve \r\n as \n, drop standalone progress-spinner CRs cleanly.
            if (i + 1 < input.size() && input[i + 1] == '\n') {
                ++i;
                continue;
            }
            ++i;
            continue;
        }
        out.push_back(input[i++]);
    }
    return out;
}

bool is_process_admin() {
#ifdef _WIN32
    BOOL is_admin = FALSE;
    SID_IDENTIFIER_AUTHORITY nt_auth = SECURITY_NT_AUTHORITY;
    PSID admin_group = nullptr;
    if (AllocateAndInitializeSid(&nt_auth, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admin_group)) {
        CheckTokenMembership(nullptr, admin_group, &is_admin);
        FreeSid(admin_group);
    }
    return is_admin != FALSE;
#else
    return false;
#endif
}

ProcessResult run_process(const std::string& executable,
                          const std::vector<std::string>& args,
                          int timeout_ms) {
    ProcessResult res;
    const auto t0 = std::chrono::steady_clock::now();

#ifndef _WIN32
    (void)executable; (void)args; (void)timeout_ms;
    res.error = "Windows CreateProcess runner requires Windows.";
    return res;
#else
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE out_read = nullptr, out_write = nullptr;
    if (!CreatePipe(&out_read, &out_write, &sa, 0)) {
        res.error = "Failed to create stdout pipe.";
        return res;
    }
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE err_read = nullptr, err_write = nullptr;
    if (!CreatePipe(&err_read, &err_write, &sa, 0)) {
        CloseHandle(out_read);
        CloseHandle(out_write);
        res.error = "Failed to create stderr pipe.";
        return res;
    }
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);

    std::string cmdline = quote_win_arg(executable);
    for (const auto& a : args) {
        cmdline.push_back(' ');
        cmdline.append(quote_win_arg(a));
    }
    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = out_write;
    si.hStdError = err_write;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessA(
        nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

    CloseHandle(out_write);
    CloseHandle(err_write);

    if (!ok) {
        res.error = "Failed to launch '" + executable + "' (error " + std::to_string(GetLastError()) + ")";
        CloseHandle(out_read);
        CloseHandle(err_read);
        return res;
    }
    res.launched = true;

    constexpr std::size_t kMaxCapture = 4 * 1024 * 1024;
    std::vector<char> buf(16 * 1024);
    const auto deadline = t0 + std::chrono::milliseconds(timeout_ms);

    auto drain_pipe = [&](HANDLE h, std::string& dst) {
        DWORD avail = 0;
        while (dst.size() < kMaxCapture && PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            const DWORD to_read = static_cast<DWORD>(std::min<std::size_t>(avail, buf.size()));
            DWORD got = 0;
            if (!ReadFile(h, buf.data(), to_read, &got, nullptr) || got == 0) break;
            dst.append(buf.data(), got);
        }
    };

    while (true) {
        drain_pipe(out_read, res.stdout_text);
        drain_pipe(err_read, res.stderr_text);

        if (WaitForSingleObject(pi.hProcess, 40) == WAIT_OBJECT_0) {
            drain_pipe(out_read, res.stdout_text);
            drain_pipe(err_read, res.stderr_text);
            break;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            res.timed_out = true;
            TerminateProcess(pi.hProcess, 124);
            res.error = "Process timed out after " + std::to_string(timeout_ms) + " ms";
            break;
        }
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(pi.hProcess, &exit_code)) {
        res.exit_code = static_cast<int>(exit_code);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(out_read);
    CloseHandle(err_read);
    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
#endif
}

} // namespace igris::pm
