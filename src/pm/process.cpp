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
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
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

std::string escape_cmd_arg(const std::string& arg) {
    std::string out;
    out.reserve(arg.size() * 2);
    for (char c : arg) {
        if (c == '\r' || c == '\n') continue;
        if (c == '^' || c == '&' || c == '|' || c == '<' || c == '>' ||
            c == '(' || c == ')' || c == '!' || c == '%') {
            out.push_back('^');
        }
        out.push_back(c);
    }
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
    int out_pipe[2]{-1, -1};
    int err_pipe[2]{-1, -1};
    if (pipe(out_pipe) != 0) {
        res.error = "Failed to create stdout pipe.";
        return res;
    }
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        res.error = "Failed to create stderr pipe.";
        return res;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        res.error = std::string("fork failed: ") + std::strerror(errno);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        return res;
    }
    if (pid == 0) {
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);

        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char*>(executable.c_str()));
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);
        execvp(executable.c_str(), argv.data());
        _exit(127);
    }

    close(out_pipe[1]);
    close(err_pipe[1]);
    res.launched = true;

    fcntl(out_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(err_pipe[0], F_SETFL, O_NONBLOCK);

    constexpr std::size_t kMaxCapture = 4 * 1024 * 1024;
    char buf[16 * 1024];
    const auto deadline = t0 + std::chrono::milliseconds(timeout_ms);
    bool out_open = true, err_open = true;

    while (out_open || err_open) {
        if (std::chrono::steady_clock::now() > deadline) {
            res.timed_out = true;
            kill(pid, SIGKILL);
            res.error = "Process timed out after " + std::to_string(timeout_ms) + " ms";
            break;
        }
        struct pollfd fds[2]{};
        int nfds = 0;
        int out_idx = -1, err_idx = -1;
        if (out_open) { out_idx = nfds; fds[nfds++] = {out_pipe[0], POLLIN, 0}; }
        if (err_open) { err_idx = nfds; fds[nfds++] = {err_pipe[0], POLLIN, 0}; }
        poll(fds, nfds, 50);

        if (out_idx >= 0 && (fds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = read(out_pipe[0], buf, sizeof(buf));
            if (n > 0) {
                if (res.stdout_text.size() < kMaxCapture) {
                    res.stdout_text.append(buf, static_cast<std::size_t>(n));
                }
            } else if (n == 0) {
                out_open = false;
            }
        }
        if (err_idx >= 0 && (fds[err_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = read(err_pipe[0], buf, sizeof(buf));
            if (n > 0) {
                if (res.stderr_text.size() < kMaxCapture) {
                    res.stderr_text.append(buf, static_cast<std::size_t>(n));
                }
            } else if (n == 0) {
                err_open = false;
            }
        }
    }

    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) res.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) res.exit_code = 128 + WTERMSIG(status);

    close(out_pipe[0]);
    close(err_pipe[0]);
    res.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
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
        while (PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            const DWORD to_read = static_cast<DWORD>(std::min<std::size_t>(avail, buf.size()));
            DWORD got = 0;
            if (!ReadFile(h, buf.data(), to_read, &got, nullptr) || got == 0) break;
            if (dst.size() < kMaxCapture) {
                const std::size_t take = std::min<std::size_t>(got, kMaxCapture - dst.size());
                dst.append(buf.data(), take);
            }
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
