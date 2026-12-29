#include "net.hpp"
#include "pm/cli.hpp"
#include "pm/db.hpp"
#include "pm/env.hpp"
#include "pm/image.hpp"
#include "pm/installer.hpp"
#include "pm/mcp.hpp"
#include "pm/media.hpp"
#include "pm/process.hpp"
#include "pm/profiles.hpp"
#include "pm/safe_bridge.hpp"
#include "pm/sources.hpp"
#include "pm/sys.hpp"
#include "pm/toolchains.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

void print_usage() {
    std::cout << "IGRIS v2.2.0 - Intelligent Windows Package & Dependency Manager\n"
              << "One system. Every dependency. Complete control.\n\n"
              << "Usage:\n"
              << "  igris search <query> [--json]          Search WinGet, Scoop, Choco & GitHub (--online)\n"
              << "  igris sources                          Show detected package managers & sources\n"
              << "  igris install <pkg|id> [options]       Install & track package + dependencies\n"
              << "  igris install-file <path|url> [opts]   Install EXE/MSI/ZIP/PS1 with SHA-256 & Zip-Slip guard\n"
              << "  igris uninstall <pkg|id>               Remove package (preserves shared runtimes)\n"
              << "  igris upgrade <pkg|id> | --all         Upgrade one or all packages\n"
              << "  igris list [--igris-only] [--json]     List installed packages\n"
              << "  igris info <pkg|id>                    Show package metadata\n"
              << "  igris outdated [--json]                List available upgrades\n"
              << "  igris sync                             Sync IGRIS DB with installed WinGet packages\n"
              << "  igris deps check                       List shared runtimes & reference counts\n"
              << "  igris deps tree <pkg>                  Show dependency tree for a package\n"
              << "  igris deps why <dep>                   Show why a dependency is installed\n"
              << "  igris deps reverse <dep>               Show packages depending on a runtime\n"
              << "  igris deps cleanup                     Show safe unused IGRIS-managed deps\n"
              << "  igris env <path|doctor|clean|get|add-path>  Inspect & safely manage Windows PATH/env\n"
              << "  igris db <backup [file]|restore <file>>   Backup or restore igris_pm.db\n"
              << "  igris profile <cmd> [args]             Create, add, install, export/import profiles\n"
              << "  igris sys <cmd> [args]                 Windows system tools (info/disk/ports/ps/kill/clean)\n"
              << "  igris history [--json]                 Show installation & operation history\n"
              << "  igris doctor                           Inspect system, WinGet, DB & runtimes\n"
              << "  igris hash <file>                      Compute SHA-256 via memory-safe Rust core\n"
              << "  igris git <args...>                    Run Git commands (auto-checks if Git is installed)\n"
              << "  igris js|npm|py|pip|uv|cpp|beru|rs|cargo <args...>  Fastest ecosystem runner (bun/uv/beru/cargo)\n"
              << "  igris new <cpp|rs|py|js> <name>        Scaffold a new project via beru/cargo/uv/bun\n"
              << "  igris completions <pwsh|bash|zsh|fish> Print shell tab-completion script\n"
              << "  igris web <query>                      Quick DuckDuckGo Instant Answer lookup\n"
              << "  igris image <search|download> <query>  Search & download images (--limit N --out dir)\n"
              << "  igris pdf <search|download> <q|url>    Search & download PDFs (Commons + arXiv)\n"
              << "  igris video <search|download> <q|url>  Search & download videos (direct or yt-dlp)\n"
              << "  igris self-update                      Download & apply latest IGRIS release\n"
              << "  igris mcp                              Run as stdio MCP server for AI agents\n"
              << "  igris fetch <url> [options]            Fast HTTP/HTTPS CLI (--urls file.txt for parallel)\n"
              << "  igris --version                        Show version\n"
              << "  igris --help                           Show this help\n\n"
              << "Fetch options:\n"
              << "  -X, --method <VERB>    HTTP method (GET, POST, PUT, PATCH, DELETE, HEAD)\n"
              << "  -H, --header <K: V>    Custom header (repeatable)\n"
              << "  -d, --data <body|@f>   Request body (auto-sets JSON Content-Type for {...})\n"
              << "  -o, --output <file>    Binary-safe download to file (up to 256 MB)\n"
              << "  -C, --continue         Resume partial download (HTTP Range)\n"
              << "  -i, --include          Include HTTP response headers in stdout\n"
              << "  -I, --head             Send HEAD request and print headers only\n"
              << "  -f, --fail             Exit non-zero (22) on HTTP >= 400\n"
              << "  -s, --silent           Suppress stderr transfer summary\n"
              << "  -t, --timeout <sec>    Request timeout in seconds (default: 30)\n"
              << "      --no-adblock       Disable built-in ad/tracker blocklist\n";
}

int parse_timeout_ms(const std::string& raw) {
    try {
        std::size_t idx = 0;
        const long long sec = std::stoll(raw, &idx);
        if (idx != raw.size() || sec <= 0) return -1;
        const long long clamped = std::min<long long>(sec, 3600);
        return static_cast<int>(clamped * 1000);
    } catch (...) {
        return -1;
    }
}

int cmd_fetch(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: igris fetch <url> [-X VERB] [-H \"K: V\"] [-d body|@file] [-o file] [-C] [-i] [-I] [-f] [-s] [-t sec] [--urls file.txt]\n";
        return 1;
    }

    // Parallel batch download mode: `igris fetch --urls urls.txt [--timeout sec] [--no-adblock]`
    for (int i = 2; i < argc - 1; ++i) {
        if (std::string(argv[i]) == "--urls") {
            const char* list_path = argv[i + 1];
            int batch_timeout_ms = 30000;
            bool batch_adblock = true;
            for (int j = 2; j < argc; ++j) {
                const std::string f = argv[j];
                if ((f == "-t" || f == "--timeout") && j + 1 < argc) {
                    const int ms = parse_timeout_ms(argv[++j]);
                    if (ms < 0) {
                        std::cerr << "Error: invalid timeout value: " << argv[j] << "\n";
                        return 1;
                    }
                    batch_timeout_ms = ms;
                } else if (f == "--no-adblock") {
                    batch_adblock = false;
                }
            }
            std::ifstream fin(list_path);
            if (!fin) {
                std::cerr << "Error: cannot read URL list: " << list_path << "\n";
                return 1;
            }
            std::vector<std::string> urls;
            std::string line;
            while (std::getline(fin, line)) {
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.erase(line.begin());
                if (!line.empty() && line.front() != '#') urls.push_back(line);
            }
            if (urls.empty()) {
                std::cerr << "No URLs found in " << list_path << "\n";
                return 1;
            }
            // Pre-assign unique filenames to avoid parallel write races on identical basenames.
            std::unordered_set<std::string> used_names;
            std::vector<std::pair<std::string, std::string>> jobs;
            jobs.reserve(urls.size());
            for (const auto& u : urls) {
                const auto q = u.find_first_of("?#");
                const std::string clean = (q == std::string::npos) ? u : u.substr(0, q);
                const auto slash = clean.find_last_of('/');
                const std::string raw_name = (slash == std::string::npos) ? "download.bin" : clean.substr(slash + 1);
                std::string fname = igris::safe::sanitize_filename(raw_name.empty() ? "download.bin" : raw_name);
                if (used_names.count(fname) > 0) {
                    const std::filesystem::path p(fname);
                    const std::string stem = p.stem().string();
                    const std::string ext = p.extension().string();
                    int n = 2;
                    do {
                        fname = stem + "_" + std::to_string(n++) + ext;
                    } while (used_names.count(fname) > 0);
                }
                used_names.insert(fname);
                jobs.emplace_back(u, fname);
            }
            constexpr std::size_t kMaxWorkers = 4;
            const std::size_t workers = std::min(kMaxWorkers, jobs.size());
            std::atomic<std::size_t> next_idx{0};
            std::atomic<int> ok{0};
            std::vector<std::future<void>> futs;
            futs.reserve(workers);
            for (std::size_t w = 0; w < workers; ++w) {
                futs.push_back(std::async(std::launch::async, [&]() {
                    while (true) {
                        const std::size_t idx = next_idx.fetch_add(1);
                        if (idx >= jobs.size()) break;
                        const auto& [u, fname] = jobs[idx];
                        if (!igris::safe::validate_url(u)) {
                            std::cerr << "[FAIL] Rejected unsafe URL: " << u << "\n";
                            continue;
                        }
                        std::ofstream out(fname, std::ios::binary | std::ios::trunc);
                        if (!out) {
                            std::cerr << "[FAIL] Cannot open output file: " << fname << "\n";
                            continue;
                        }
                        scout::HttpRequestOptions o;
                        o.timeout_ms = batch_timeout_ms;
                        o.apply_adblock = batch_adblock;
                        o.max_body_bytes = 256 * 1024 * 1024;
                        o.on_chunk = [&out](const char* data, std::size_t n) -> bool {
                            out.write(data, static_cast<std::streamsize>(n));
                            return !out.fail();
                        };
                        const auto r = scout::http_request(u, o);
                        out.close();
                        if (!r.ok() || out.fail()) {
                            std::error_code ec;
                            std::filesystem::remove(fname, ec);
                            std::cerr << "[FAIL] " << u << " ("
                                      << (r.error.empty() ? (out.fail() ? "write failed" : ("HTTP " + std::to_string(r.status_code))) : r.error)
                                      << ")\n";
                            continue;
                        }
                        std::cerr << "[OK] " << fname << " (" << r.bytes_received << " bytes, "
                                  << std::fixed << std::setprecision(1) << r.elapsed_ms << " ms)\n";
                        ok.fetch_add(1);
                    }
                }));
            }
            for (auto& f : futs) f.get();
            const int ok_count = ok.load();
            std::cout << "Downloaded " << ok_count << "/" << urls.size() << " file(s).\n";
            return (ok_count == static_cast<int>(urls.size())) ? 0 : 1;
        }
    }

    std::string url;
    std::string output_path;
    scout::HttpRequestOptions opts;
    opts.timeout_ms = 30000;
    opts.max_body_bytes = 256 * 1024 * 1024;
    opts.apply_adblock = true;
    bool include_headers = false;
    bool head_only = false;
    bool fail_http = false;
    bool silent = false;
    bool resume = false;

    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "-X" || a == "--method") && i + 1 < argc) {
            opts.method = argv[++i];
        } else if ((a == "-H" || a == "--header") && i + 1 < argc) {
            opts.extra_headers.emplace_back(argv[++i]);
        } else if ((a == "-d" || a == "--data") && i + 1 < argc) {
            std::string body = argv[++i];
            if (!body.empty() && body.front() == '@') {
                std::ifstream fin(body.substr(1), std::ios::binary);
                if (!fin) {
                    std::cerr << "Error: cannot read data file: " << body.substr(1) << "\n";
                    return 1;
                }
                opts.post_body.assign((std::istreambuf_iterator<char>(fin)),
                                      std::istreambuf_iterator<char>());
            } else {
                opts.post_body = std::move(body);
            }
            if (opts.method == "GET") opts.method = "POST";
            if (opts.content_type.empty() && !opts.post_body.empty()) {
                const char fc = opts.post_body.front();
                opts.content_type = (fc == '{' || fc == '[')
                    ? "application/json"
                    : "application/x-www-form-urlencoded";
            }
        } else if ((a == "-o" || a == "--output") && i + 1 < argc) {
            output_path = argv[++i];
        } else if (a == "-C" || a == "--continue") {
            resume = true;
        } else if (a == "-i" || a == "--include") {
            include_headers = true;
        } else if (a == "-I" || a == "--head") {
            head_only = true;
            opts.method = "HEAD";
        } else if (a == "-f" || a == "--fail") {
            fail_http = true;
        } else if (a == "-s" || a == "--silent") {
            silent = true;
        } else if ((a == "-t" || a == "--timeout") && i + 1 < argc) {
            const int ms = parse_timeout_ms(argv[++i]);
            if (ms < 0) {
                std::cerr << "Error: invalid timeout value: " << argv[i] << "\n";
                return 1;
            }
            opts.timeout_ms = ms;
        } else if (a == "--no-adblock") {
            opts.apply_adblock = false;
        } else if (url.empty() && !a.empty() && a.front() != '-') {
            url = a;
        } else {
            std::cerr << "Unknown option: " << a << "\n";
            return 1;
        }
    }

    if (url.empty()) {
        std::cerr << "Error: missing URL.\n";
        return 1;
    }
    url = scout::normalize_url(url);
    if (!igris::safe::validate_url(url)) {
        std::cerr << "Error: unsafe or unsupported URL rejected by igris-safe: " << url << "\n";
        return 1;
    }

    std::uintmax_t existing_bytes = 0;
    if (resume && !output_path.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(output_path, ec)) {
            existing_bytes = std::filesystem::file_size(output_path, ec);
            if (existing_bytes > 0) {
                opts.extra_headers.push_back("Range: bytes=" + std::to_string(existing_bytes) + "-");
            }
        }
    }

    std::ofstream stream_out;
    const bool use_stream = (!output_path.empty() && !(resume && existing_bytes > 0));
    const std::string temp_output_path = output_path + ".igris.part";
    if (use_stream) {
        const auto parent = std::filesystem::path(output_path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent);
        stream_out.open(temp_output_path, std::ios::binary | std::ios::trunc);
        if (!stream_out) {
            std::cerr << "Error: failed to open temporary output file: " << temp_output_path << "\n";
            return 1;
        }
        opts.on_chunk = [&stream_out](const char* data, std::size_t n) -> bool {
            stream_out.write(data, static_cast<std::streamsize>(n));
            return !stream_out.fail();
        };
    }

    const auto resp = scout::http_request(url, opts);
    if (use_stream) {
        stream_out.close();
    }
    if (!resp.error.empty()) {
        if (use_stream) {
            std::error_code ec;
            std::filesystem::remove(temp_output_path, ec);
        }
        std::cerr << "Error: " << resp.error << "\n";
        return 1;
    }

    if (!output_path.empty()) {
        if (!use_stream) {
            const auto parent = std::filesystem::path(output_path).parent_path();
            if (!parent.empty()) std::filesystem::create_directories(parent);
            const bool append_mode = (resume && existing_bytes > 0 && resp.status_code == 206);
            std::ofstream fout(output_path, std::ios::binary | (append_mode ? std::ios::app : std::ios::trunc));
            if (!fout) {
                std::cerr << "Error: failed to open output file: " << output_path << "\n";
                return 1;
            }
            fout.write(resp.body.data(), static_cast<std::streamsize>(resp.body.size()));
            fout.close();
            if (fout.fail()) {
                std::cerr << "Error: failed writing to output file: " << output_path << "\n";
                return 1;
            }
        } else {
            if (stream_out.fail()) {
                std::error_code ec;
                std::filesystem::remove(temp_output_path, ec);
                std::cerr << "Error: failed writing to temporary file: " << temp_output_path << "\n";
                return 1;
            }
            if (fail_http && resp.status_code >= 400) {
                std::error_code ec;
                std::filesystem::remove(temp_output_path, ec);
                return 22;
            }
            std::error_code ren_ec;
            std::filesystem::rename(temp_output_path, output_path, ren_ec);
            if (ren_ec) {
                // Windows rename may fail when destination already exists; replace cleanly.
                std::filesystem::remove(output_path, ren_ec);
                ren_ec.clear();
                std::filesystem::rename(temp_output_path, output_path, ren_ec);
                if (ren_ec) {
                    std::cerr << "Error: failed to finalize output file: " << ren_ec.message() << "\n";
                    return 1;
                }
            }
        }
        if (!silent) {
            const std::size_t total_bytes = use_stream ? resp.bytes_received : resp.body.size();
            const double kb = static_cast<double>(total_bytes) / 1024.0;
            const double secs = std::max(0.001, resp.elapsed_ms / 1000.0);
            const double kbps = kb / secs;
            std::cerr << "[####################] 100%  "
                      << std::fixed << std::setprecision(1) << kb << " KB ("
                      << kbps << " KB/s, " << resp.elapsed_ms << " ms) -> "
                      << output_path << "\n";
        }
    } else {
        if (include_headers || head_only) {
            std::cout << resp.raw_headers;
            if (!resp.raw_headers.empty() && resp.raw_headers.back() != '\n') std::cout << "\n";
        }
        if (!head_only) {
            std::cout.write(resp.body.data(), static_cast<std::streamsize>(resp.body.size()));
        }
        std::cout << std::flush;
        if (!silent && !head_only) {
            std::cerr << "\n[igris fetch] HTTP " << resp.status_code << " | "
                      << std::fixed << std::setprecision(1) << (static_cast<double>(resp.body.size()) / 1024.0) << " KB | "
                      << resp.elapsed_ms << " ms\n";
        }
    }

    if (fail_http && resp.status_code >= 400) return 22;
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            print_usage();
            return 0;
        }

        const std::string cmd = argv[1];
        if (cmd == "help" || cmd == "-h" || cmd == "--help") {
            print_usage();
            return 0;
        }
        if (cmd == "version" || cmd == "-v" || cmd == "--version") {
            std::cout << "IGRIS v2.2.0 (One system. Every dependency. Complete control.)\n";
            return 0;
        }
        if (cmd == "search") return igris::pm::cmd_pm_search(argc, argv);
        if (cmd == "sources") return igris::pm::cmd_sources(argc, argv);
        if (cmd == "install") return igris::pm::cmd_install(argc, argv);
        if (cmd == "install-file") return igris::pm::cmd_install_file(argc, argv);
        if (cmd == "uninstall") return igris::pm::cmd_uninstall(argc, argv);
        if (cmd == "upgrade") return igris::pm::cmd_upgrade(argc, argv);
        if (cmd == "list") return igris::pm::cmd_list(argc, argv);
        if (cmd == "info") return igris::pm::cmd_info(argc, argv);
        if (cmd == "outdated") return igris::pm::cmd_outdated(argc, argv);
        if (cmd == "sync") return igris::pm::cmd_sync(argc, argv);
        if (cmd == "history") return igris::pm::cmd_history(argc, argv);
        if (cmd == "doctor") return igris::pm::cmd_doctor(argc, argv);
        if (cmd == "env") return igris::pm::cmd_env(argc, argv);
        if (cmd == "db") {
            const std::string sub = (argc >= 3) ? argv[2] : "";
            const std::filesystem::path db_file = igris::pm::default_pm_db_path();
            if (sub == "backup") {
                const std::filesystem::path dst = (argc >= 4)
                    ? std::filesystem::path(argv[3])
                    : (db_file.parent_path() / "igris_pm.backup.db");
                igris::pm::PackageDB db(db_file.string());
                if (!db.is_open() || !db.backup_to(dst.string())) {
                    std::cerr << "Error: backup failed: " << db.last_error() << "\n";
                    return 1;
                }
                std::cout << "[OK] Database backed up atomically -> " << dst.string() << "\n";
                return 0;
            }
            if (sub == "restore" && argc >= 4) {
                const std::filesystem::path src = argv[3];
                if (!std::filesystem::exists(src)) {
                    std::cerr << "Error: backup file not found: " << src.string() << "\n";
                    return 1;
                }
                std::error_code ec;
                std::filesystem::copy_file(src, db_file, std::filesystem::copy_options::overwrite_existing, ec);
                if (ec) {
                    std::cerr << "Error: restore failed: " << ec.message() << "\n";
                    return 1;
                }
                // Remove stale WAL/SHM files so they cannot corrupt or overwrite the restored DB.
                std::error_code rm_ec;
                std::filesystem::remove(std::filesystem::path(db_file.string() + "-wal"), rm_ec);
                std::filesystem::remove(std::filesystem::path(db_file.string() + "-shm"), rm_ec);
                const std::filesystem::path src_wal = src.string() + "-wal";
                if (std::filesystem::exists(src_wal)) {
                    std::filesystem::copy_file(src_wal, std::filesystem::path(db_file.string() + "-wal"),
                                               std::filesystem::copy_options::overwrite_existing, rm_ec);
                }
                std::cout << "[OK] Database restored from " << src.string() << "\n";
                return 0;
            }
            std::cerr << "Usage: igris db <backup [file]|restore <file>>\n";
            return 1;
        }
        if (cmd == "profile") return igris::pm::cmd_profile(argc, argv);
        if (cmd == "sys") return igris::pm::cmd_sys(argc, argv);
        if (cmd == "js" || cmd == "npm" || cmd == "py" || cmd == "pip" ||
            cmd == "uv" || cmd == "cpp" || cmd == "beru" || cmd == "rs" || cmd == "cargo") {
            return igris::pm::cmd_toolchain(cmd.c_str(), argc, argv);
        }
        if (cmd == "new") {
            if (argc < 4) {
                std::cerr << "Usage: igris new <cpp|rs|py|js> <project-name>\n";
                return 1;
            }
            const std::string lang = argv[2];
            const std::string name = argv[3];
            if (lang == "cpp" || lang == "beru") {
                const auto pr = igris::pm::run_process("beru", {"init", name}, 60000);
                if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
                if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
                return pr.exit_code;
            }
            if (lang == "rs" || lang == "rust" || lang == "cargo") {
                const auto pr = igris::pm::run_process("cargo", {"new", name}, 60000);
                if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
                if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
                return pr.exit_code;
            }
            if (lang == "py" || lang == "python" || lang == "uv") {
                const auto pr = igris::pm::run_process("uv", {"init", name}, 60000);
                if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
                if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
                return pr.exit_code;
            }
            if (lang == "js" || lang == "ts" || lang == "bun") {
                const auto pr = igris::pm::run_process("bun", {"init", "-y", name}, 60000);
                if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
                if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
                return pr.exit_code;
            }
            std::cerr << "Unknown template '" << lang << "'. Choose: cpp, rs, py, js\n";
            return 1;
        }
        if (cmd == "completions") {
            const std::string sh = (argc >= 3) ? argv[2] : "pwsh";
            if (sh == "pwsh" || sh == "powershell") {
                std::cout << "Register-ArgumentCompleter -Native -CommandName igris -ScriptBlock {\n"
                          << "    param($wordToComplete, $commandAst, $cursorPosition)\n"
                          << "    $cmds = 'search','install','install-file','uninstall','upgrade','list','info','outdated','sources','deps','env','profile','sys','db','fetch','hash','git','js','npm','py','pip','uv','cpp','beru','rs','cargo','new','completions','history','doctor','help','version'\n"
                          << "    $cmds | Where-Object { $_ -like \"$wordToComplete*\" } | ForEach-Object {\n"
                          << "        [System.Management.Automation.CompletionResult]::new($_, $_, 'ParameterValue', $_)\n"
                          << "    }\n"
                          << "}\n";
                return 0;
            }
            if (sh == "bash" || sh == "zsh") {
                std::cout << "_igris_completions() {\n"
                          << "    local cur=\"${COMP_WORDS[COMP_CWORD]}\"\n"
                          << "    local cmds=\"search install install-file uninstall upgrade list info outdated sources deps env profile sys db fetch hash git js npm py pip uv cpp beru rs cargo new completions history doctor help version\"\n"
                          << "    COMPREPLY=( $(compgen -W \"$cmds\" -- \"$cur\") )\n"
                          << "}\n"
                          << "complete -F _igris_completions igris\n";
                return 0;
            }
            if (sh == "fish") {
                std::cout << "set -l igris_cmds search install install-file uninstall upgrade list info outdated sources deps env profile sys db fetch hash git js npm py pip uv cpp beru rs cargo new completions history doctor help version\n"
                          << "complete -c igris -f -a \"$igris_cmds\"\n";
                return 0;
            }
            std::cerr << "Usage: igris completions <pwsh|bash|zsh|fish>\n";
            return 1;
        }
        if (cmd == "hash") {
            if (argc < 3) {
                std::cerr << "Usage: igris hash <file>\n";
                return 1;
            }
            if (!igris::safe::is_available()) {
                std::cerr << "Error: igris_safe.dll not found.\n";
                return 1;
            }
            std::string hex;
            if (!igris::safe::sha256_file(argv[2], hex)) {
                std::cerr << "Error: failed to hash file: " << argv[2] << "\n";
                return 1;
            }
            std::cout << hex << "  " << argv[2] << "\n";
            return 0;
        }
        if (cmd == "deps") return igris::pm::cmd_deps(argc, argv);
        if (cmd == "git") {
            std::vector<std::string> git_args;
            for (int i = 2; i < argc; ++i) {
                git_args.emplace_back(argv[i]);
            }
            if (git_args.empty()) {
                std::cerr << "Usage: igris git <args...> (e.g. igris git status, igris git clone <url>)\n";
                return 1;
            }
            const auto pr = igris::pm::run_process("git", git_args, 300000);
            if (!pr.launched) {
                std::cerr << "Error: Git is not installed or not on PATH.\n"
                          << "Tip: install it with `igris install Git.Git`\n";
                return 1;
            }
            if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
            if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
            return pr.exit_code;
        }
        if (cmd == "image") return igris::pm::cmd_image(argc, argv);
        if (cmd == "pdf") return igris::pm::cmd_pdf(argc, argv);
        if (cmd == "video") return igris::pm::cmd_video(argc, argv);
        if (cmd == "mcp") return igris::pm::cmd_mcp(argc, argv);
        if (cmd == "fetch") return cmd_fetch(argc, argv);
        if (cmd == "web") {
            if (argc < 3) {
                std::cerr << "Usage: igris web <query>\n";
                return 1;
            }
            std::string q;
            for (int i = 2; i < argc; ++i) {
                if (i > 2) q += '+';
                for (unsigned char c : std::string(argv[i])) {
                    if (std::isalnum(c) || c == '-' || c == '_') q.push_back(static_cast<char>(c));
                    else if (c == ' ') q.push_back('+');
                    else {
                        static constexpr char kHex[] = "0123456789ABCDEF";
                        q.push_back('%'); q.push_back(kHex[c >> 4]); q.push_back(kHex[c & 15]);
                    }
                }
            }
            const auto r = scout::http_get("https://api.duckduckgo.com/?q=" + q + "&format=json&no_html=1&skip_disambig=1", 12000);
            if (!r.ok()) {
                std::cerr << "Error: " << (r.error.empty() ? ("HTTP " + std::to_string(r.status_code)) : r.error) << "\n";
                return 1;
            }
            auto get_field = [&](const std::string& key) -> std::string {
                const std::string needle = "\"" + key + "\"";
                std::size_t search_from = 0;
                while (true) {
                    const auto p = r.body.find(needle, search_from);
                    if (p == std::string::npos) return "";
                    std::size_t i = p + needle.size();
                    while (i < r.body.size() && std::isspace(static_cast<unsigned char>(r.body[i]))) ++i;
                    if (i >= r.body.size() || r.body[i] != ':') {
                        search_from = p + needle.size();
                        continue;
                    }
                    ++i;
                    while (i < r.body.size() && std::isspace(static_cast<unsigned char>(r.body[i]))) ++i;
                    if (i >= r.body.size() || r.body[i] != '"') return "";
                    ++i;
                    std::string out;
                    while (i < r.body.size() && r.body[i] != '"') {
                        if (r.body[i] == '\\' && i + 1 < r.body.size()) {
                            const char e = r.body[i + 1];
                            if (e == 'n') { out.push_back('\n'); i += 2; }
                            else if (e == 'r') { out.push_back('\r'); i += 2; }
                            else if (e == 't') { out.push_back('\t'); i += 2; }
                            else if (e == 'u' && i + 5 < r.body.size()) {
                                unsigned int cp = 0;
                                bool valid = true;
                                for (int k = 0; k < 4; ++k) {
                                    const char h = r.body[i + 2 + k];
                                    cp <<= 4;
                                    if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                                    else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                                    else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                                    else { valid = false; break; }
                                }
                                if (valid && cp < 0x80) out.push_back(static_cast<char>(cp));
                                else out.push_back('?');
                                i += 6;
                            } else {
                                out.push_back(e);
                                i += 2;
                            }
                        } else {
                            out.push_back(r.body[i++]);
                        }
                    }
                    return out;
                }
            };
            const std::string heading = get_field("Heading");
            const std::string abs = get_field("AbstractText");
            const std::string src = get_field("AbstractURL");
            if (!heading.empty()) std::cout << heading << "\n";
            if (!abs.empty()) std::cout << abs << "\n";
            if (!src.empty()) std::cout << "Source: " << src << "\n";
            if (heading.empty() && abs.empty()) {
                std::cout << "No instant answer found. Try a more specific query or `igris search <pkg> --online`.\n";
            }
            return 0;
        }
        if (cmd == "self-update") {
#ifdef _WIN32
            std::cout << "Updating IGRIS from KnightShadows/Igris latest release...\n";
            const auto pr = igris::pm::run_process(
                "powershell",
                {"-NoProfile", "-Command",
                 "irm https://raw.githubusercontent.com/KnightShadows/Igris/main/install.ps1 | iex"},
                120000);
#else
            std::cout << "Updating IGRIS from KnightShadows/Igris latest release...\n";
            const auto pr = igris::pm::run_process(
                "sh",
                {"-c", "curl -fsSL https://raw.githubusercontent.com/KnightShadows/Igris/main/install.sh | sh"},
                120000);
#endif
            if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
            if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
            return pr.exit_code;
        }

        std::cerr << "Unknown command: " << cmd << "\n\n";
        print_usage();
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}
