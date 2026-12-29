#pragma once

#include <string>
#include <vector>

namespace igris::pm {

struct ProcessResult {
    bool launched = false;
    bool timed_out = false;
    int exit_code = -1;
    std::string stdout_text;
    std::string stderr_text;
    std::string error;
    double elapsed_ms = 0.0;
};

// Properly quote a single Windows command-line argument (CreateProcess rules).
std::string quote_win_arg(const std::string& arg);

// Escape cmd.exe metacharacters (^, &, |, <, >, (, ), %, !) for safe cmd.exe /C calls.
std::string escape_cmd_arg(const std::string& arg);

// Execute an executable directly without a shell wrapper.
ProcessResult run_process(const std::string& executable,
                          const std::vector<std::string>& args,
                          int timeout_ms = 120000);

// Returns true when the current process has Administrator privileges.
bool is_process_admin();

// Strip ANSI escape sequences and carriage returns from CLI output.
std::string strip_ansi(const std::string& input);

} // namespace igris::pm
