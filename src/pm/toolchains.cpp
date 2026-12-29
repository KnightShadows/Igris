#include "toolchains.hpp"
#include "process.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

bool exe_exists_in_path(const std::string& name) {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return false;
    const std::string path_str = path_env;
#ifdef _WIN32
    constexpr char kSep = ';';
    const std::vector<std::string> exts = {"", ".exe", ".cmd", ".bat"};
#else
    constexpr char kSep = ':';
    const std::vector<std::string> exts = {""};
#endif
    std::size_t pos = 0;
    while (pos <= path_str.size()) {
        const auto next = path_str.find(kSep, pos);
        const std::string dir = (next == std::string::npos)
                                    ? path_str.substr(pos)
                                    : path_str.substr(pos, next - pos);
        if (!dir.empty()) {
            for (const auto& ext : exts) {
                std::error_code ec;
                if (std::filesystem::exists(std::filesystem::path(dir) / (name + ext), ec)) {
                    return true;
                }
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return false;
}

std::string pick_fast_js() {
    if (exe_exists_in_path("bun")) return "bun";
    if (exe_exists_in_path("pnpm")) return "pnpm";
    if (exe_exists_in_path("npm")) return "npm";
    return "";
}

std::string pick_fast_py() {
    if (exe_exists_in_path("uv")) return "uv";
    if (exe_exists_in_path("pip")) return "pip";
    return "";
}

int run_tool(const std::string& exe, const std::vector<std::string>& args) {
#ifdef _WIN32
    const auto r = (exe == "npm" || exe == "pnpm")
                       ? run_process("cmd.exe", [&]() {
                             std::vector<std::string> v = {"/C", exe};
                             for (const auto& a : args) {
                                 v.push_back(escape_cmd_arg(a));
                             }
                             return v;
                         }(), 300000)
                       : run_process(exe, args, 300000);
#else
    const auto r = run_process(exe, args, 300000);
#endif
    if (!r.launched) {
        std::cerr << "Error: failed to launch '" << exe << "': " << r.error << "\n";
        return 1;
    }
    if (!r.stdout_text.empty()) std::cout << r.stdout_text;
    if (!r.stderr_text.empty()) std::cerr << r.stderr_text;
    return r.exit_code;
}

} // namespace

int cmd_toolchain(const char* family_c, int argc, char** argv) {
    const std::string family = family_c ? family_c : "";
    std::vector<std::string> args;
    for (int i = 2; i < argc; ++i) args.emplace_back(argv[i]);

    if (family == "js" || family == "npm") {
        const std::string tool = pick_fast_js();
        if (tool.empty()) {
            std::cerr << "No JS runtime found (bun/pnpm/npm). Install with: igris install Oven-sh.Bun\n";
            return 1;
        }
        std::cerr << "[igris] using " << tool << "\n";
        if (tool == "npm" && !args.empty() && args[0] == "install") {
            args.emplace_back("--prefer-offline");
            args.emplace_back("--no-audit");
            args.emplace_back("--no-fund");
        }
        return run_tool(tool, args);
    }

    if (family == "py" || family == "pip" || family == "uv") {
        const std::string tool = pick_fast_py();
        if (tool.empty()) {
            std::cerr << "No Python package manager found (uv/pip). Install with: igris install astral-sh.uv\n";
            return 1;
        }
        std::cerr << "[igris] using " << tool << "\n";
        if (tool == "uv" && !args.empty() &&
            (args[0] == "install" || args[0] == "uninstall" || args[0] == "freeze" || args[0] == "list")) {
            args.insert(args.begin(), "pip");
        }
        return run_tool(tool, args);
    }

    if (family == "cpp" || family == "beru") {
        if (!exe_exists_in_path("beru")) {
            std::cerr << "Beru not found on PATH.\n";
            return 1;
        }
        std::cerr << "[igris] using beru\n";
        return run_tool("beru", args);
    }

    if (family == "rs" || family == "cargo") {
        if (!exe_exists_in_path("cargo")) {
            std::cerr << "Cargo not found on PATH. Install with: igris install Rustlang.Rustup\n";
            return 1;
        }
        std::cerr << "[igris] using cargo\n";
        return run_tool("cargo", args);
    }

    std::cerr << "Unknown toolchain family: " << family << "\n";
    return 1;
}

} // namespace igris::pm
