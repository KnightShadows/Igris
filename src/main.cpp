#include "browser_engine.hpp"
#include "ddg.hpp"
#include "graphics.hpp"
#include "headless.hpp"
#include "index.hpp"
#include "indexer.hpp"
#include "mcp.hpp"
#include "media.hpp"
#include "net.hpp"
#include "pm/cli.hpp"
#include "tui.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>
#ifdef _WIN32
#include <conio.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr const char* kDefaultIndexFile = ".igris.idx";

namespace ansi {
constexpr const char* Reset = "\x1b[0m";
constexpr const char* Bold = "\x1b[1m";
constexpr const char* Dim = "\x1b[2m";
constexpr const char* Cyan = "\x1b[36m";
constexpr const char* Green = "\x1b[32m";
constexpr const char* Yellow = "\x1b[33m";
constexpr const char* Red = "\x1b[31m";
} // namespace ansi

std::string paint(const std::string& text, const char* code, bool color) {
    if (!color) {
        return text;
    }
    return std::string(code) + text + ansi::Reset;
}

std::unordered_set<std::string> parse_extensions(const std::string& csv) {
    std::unordered_set<std::string> exts;
    std::istringstream iss(csv);
    std::string item;
    while (std::getline(iss, item, ',')) {
        if (item.empty()) {
            continue;
        }
        if (item.front() != '.') {
            item.insert(item.begin(), '.');
        }
        for (char& c : item) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        exts.insert(std::move(item));
    }
    return exts;
}

void print_usage() {
    std::cout << "Igris Manager - fast C++20 Windows management, HTTP fetch, terminal browser & MCP\n\n"
              << "Usage:\n"
              << "  igris                              Launch Igris Browser TUI inside your terminal\n"
              << "  igris tui [dir] [options]          Launch the fast terminal TUI browser\n"
              << "  igris fetch <url> [options]        Fast HTTP/HTTPS CLI (replaces Invoke-WebRequest)\n"
              << "  igris mcp                          Start the MCP JSON-RPC 2.0 stdio server\n"
              << "  igris view <url>                   Render visual snapshot inside terminal\n"
              << "  igris play <url|file> [options]    Play video inside terminal (--graphics auto|sixel|kitty|halfblock)\n"
              << "  igris caps                         Show detected terminal graphics protocol\n"
              << "  igris setup                        Check & configure media/graphics prerequisites\n"
              << "  igris index <dir> [options]        Build a local BM25 index from <dir>\n"
              << "  igris search <query> [options]     Search the local index\n"
              << "  igris web <query>                  Search DuckDuckGo from the CLI\n"
              << "  igris repl [options]               Start a line-based search shell\n"
              << "  igris stats [options]              Show local index statistics\n"
              << "  igris bench [options]              Benchmark local query latency (avg, p99, QPS)\n"
              << "  igris help                         Show this help message\n\n"
              << "Common options:\n"
              << "  -i, --index <file>   Index file path (default: .igris.idx)\n"
              << "      --no-color       Disable ANSI color highlighting\n\n"
              << "Index options:\n"
              << "  -e, --ext <list>     Comma-separated extensions (e.g. md,txt,cpp,hpp)\n"
              << "      --max-mb <n>     Skip files larger than <n> MB (default: 2)\n\n"
              << "Search options:\n"
              << "  -n, --limit <k>      Maximum results to show (default: 10)\n"
              << "      --or             Match any query term instead of all terms\n\n"
              << "Query syntax:\n"
              << "  word1 word2          Match documents containing both (AND mode)\n"
              << "  word1 OR word2       Match documents containing either\n"
              << "  \"exact phrase\"       Match adjacent tokens in exact order\n"
              << "  pref*                Prefix wildcard expansion\n"
              << "  -word                Exclude documents containing word\n";
}

void print_results(const std::vector<scout::SearchResult>& results,
                   const std::string& query,
                   double elapsed_ms,
                   bool color) {
    if (results.empty()) {
        std::cout << paint("No results", ansi::Yellow, color)
                  << " for \"" << query << "\" ("
                  << std::fixed << std::setprecision(2) << elapsed_ms << " ms)\n";
        return;
    }

    std::cout << paint(std::to_string(results.size()) + " result(s)", ansi::Green, color)
              << " for \"" << query << "\" in "
              << std::fixed << std::setprecision(2) << elapsed_ms << " ms\n\n";

    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        std::ostringstream score_ss;
        score_ss << std::fixed << std::setprecision(3) << r.score;

        std::cout << paint("[" + std::to_string(i + 1) + "]", ansi::Bold, color) << " "
                  << paint(r.title, ansi::Cyan, color) << "  "
                  << paint("score=" + score_ss.str(), ansi::Dim, color) << "\n"
                  << "    " << paint(r.path, ansi::Green, color) << "\n";

        const auto snippet = scout::extract_snippet(r.path, r.matched_terms, color);
        if (!snippet.text.empty()) {
            std::cout << "    "
                      << paint("L" + std::to_string(snippet.line_number) + ":", ansi::Dim, color)
                      << " " << snippet.text << "\n";
        }
        std::cout << "\n";
    }
}

void run_query(const scout::InvertedIndex& idx,
               const std::string& query,
               const scout::SearchOptions& opts,
               bool color) {
    const auto t0 = std::chrono::steady_clock::now();
    const auto results = idx.search(query, opts);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    print_results(results, query, ms, color);
}

int cmd_index(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Error: missing directory path.\nUsage: scout index <dir> [-i file] [-e md,txt]\n";
        return 1;
    }

    std::string dir = argv[2];
    std::string index_path = kDefaultIndexFile;
    scout::IndexBuildOptions opts;

    for (int i = 3; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-i" || arg == "--index") && i + 1 < argc) {
            index_path = argv[++i];
        } else if ((arg == "-e" || arg == "--ext") && i + 1 < argc) {
            opts.extensions = parse_extensions(argv[++i]);
        } else if (arg == "--max-mb" && i + 1 < argc) {
            const double mb = std::stod(argv[++i]);
            if (mb > 0) {
                opts.max_file_bytes = static_cast<std::size_t>(mb * 1024.0 * 1024.0);
            }
        } else if (arg == "--no-color") {
            // accepted for consistency
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    if (!std::filesystem::exists(dir)) {
        std::cerr << "Error: path does not exist: " << dir << "\n";
        return 1;
    }

    scout::InvertedIndex idx;
    const auto summary = scout::index_directory(idx, dir, opts);
    idx.save(index_path);

    const auto st = idx.stats();
    std::cout << "Indexed " << summary.files_indexed << " file(s) ("
              << summary.files_skipped << " skipped) in "
              << std::fixed << std::setprecision(2) << summary.elapsed_ms << " ms\n"
              << "  Unique terms : " << st.unique_terms << "\n"
              << "  Total tokens : " << st.total_tokens << "\n"
              << "  Avg doc len  : " << std::setprecision(1) << st.avg_doc_length << " tokens\n"
              << "  Saved index  : " << index_path << "\n";
    return 0;
}

int cmd_search(int argc, char** argv) {
    std::string index_path = kDefaultIndexFile;
    scout::SearchOptions opts;
    bool color = true;
    std::vector<std::string> query_parts;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-i" || arg == "--index") && i + 1 < argc) {
            index_path = argv[++i];
        } else if ((arg == "-n" || arg == "--limit") && i + 1 < argc) {
            opts.limit = static_cast<std::size_t>(std::max(1, std::stoi(argv[++i])));
        } else if (arg == "--or") {
            opts.mode = scout::QueryMode::Or;
        } else if (arg == "--no-color") {
            color = false;
        } else {
            query_parts.push_back(std::move(arg));
        }
    }

    if (query_parts.empty()) {
        std::cerr << "Error: missing search query.\nUsage: scout search <query> [-i file] [-n limit]\n";
        return 1;
    }

    std::string query;
    for (std::size_t i = 0; i < query_parts.size(); ++i) {
        if (i > 0) {
            query += ' ';
        }
        query += query_parts[i];
    }

    const auto idx = scout::InvertedIndex::load(index_path);
    run_query(idx, query, opts, color);
    return 0;
}

int cmd_repl(int argc, char** argv) {
    std::string index_path = kDefaultIndexFile;
    scout::SearchOptions opts;
    bool color = true;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-i" || arg == "--index") && i + 1 < argc) {
            index_path = argv[++i];
        } else if ((arg == "-n" || arg == "--limit") && i + 1 < argc) {
            opts.limit = static_cast<std::size_t>(std::max(1, std::stoi(argv[++i])));
        } else if (arg == "--or") {
            opts.mode = scout::QueryMode::Or;
        } else if (arg == "--no-color") {
            color = false;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    const auto idx = scout::InvertedIndex::load(index_path);
    const auto st = idx.stats();
    std::cout << paint("scout REPL", ansi::Bold, color)
              << " (" << st.doc_count << " docs, " << st.unique_terms << " terms)\n"
              << "Type a query, or :stats, :quit\n\n";

    std::string line;
    while (true) {
        std::cout << paint("scout> ", ansi::Cyan, color) << std::flush;
        if (!std::getline(std::cin, line)) {
            break;
        }
        if (line == ":quit" || line == ":q" || line == "exit" || line == "quit") {
            break;
        }
        if (line == ":stats") {
            const auto s = idx.stats();
            std::cout << "Docs: " << s.doc_count
                      << ", Unique terms: " << s.unique_terms
                      << ", Tokens: " << s.total_tokens
                      << ", Avg len: " << std::fixed << std::setprecision(1) << s.avg_doc_length << "\n\n";
            continue;
        }
        if (line.find_first_not_of(" \t\r\n") == std::string::npos) {
            continue;
        }
        run_query(idx, line, opts, color);
    }
    return 0;
}

int cmd_tui(int argc, char** argv) {
    std::string index_path = kDefaultIndexFile;
    std::string target_dir;
    scout::IndexBuildOptions build_opts;
    scout::TuiOptions tui_opts;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-i" || arg == "--index") && i + 1 < argc) {
            index_path = argv[++i];
        } else if ((arg == "-e" || arg == "--ext") && i + 1 < argc) {
            build_opts.extensions = parse_extensions(argv[++i]);
        } else if ((arg == "-n" || arg == "--limit") && i + 1 < argc) {
            tui_opts.max_results = static_cast<std::size_t>(std::max(1, std::stoi(argv[++i])));
        } else if (arg == "--or") {
            tui_opts.initial_mode = scout::QueryMode::Or;
        } else if (!arg.empty() && arg[0] != '-') {
            target_dir = std::move(arg);
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    scout::InvertedIndex idx;
    if (!target_dir.empty()) {
        if (!std::filesystem::exists(target_dir)) {
            std::cerr << "Error: path does not exist: " << target_dir << "\n";
            return 1;
        }
        scout::index_directory(idx, target_dir, build_opts);
        tui_opts.source_label = target_dir;
    } else if (std::filesystem::exists(index_path)) {
        idx = scout::InvertedIndex::load(index_path);
        tui_opts.source_label = index_path;
    } else {
        // Launch instantaneously without crawling the user's current directory (e.g. C:\Users\<name>).
        // Pass a directory explicitly (`igris tui <dir>`) or build `.igris.idx` (`igris index <dir>`) to populate local search.
        tui_opts.source_label = "no local index";
    }

    return scout::run_tui(idx, tui_opts);
}

int cmd_bench(int argc, char** argv) {
    std::string index_path = kDefaultIndexFile;
    int iterations = 10000;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-i" || arg == "--index") && i + 1 < argc) {
            index_path = argv[++i];
        } else if ((arg == "-n" || arg == "--iters") && i + 1 < argc) {
            iterations = std::max(100, std::stoi(argv[++i]));
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    const auto idx = scout::InvertedIndex::load(index_path);
    const std::vector<std::string> queries = {
        "search",
        "bm25 ranking",
        "\"inverted index\"",
        "ber*",
        "search -ranking",
        "ranking OR beru"
    };

    std::vector<double> samples_us;
    samples_us.reserve(static_cast<std::size_t>(iterations));
    scout::SearchOptions opts;
    opts.limit = 10;

    std::size_t total_hits = 0;
    const auto bench_start = std::chrono::steady_clock::now();
    for (int i = 0; i < iterations; ++i) {
        const auto& q = queries[static_cast<std::size_t>(i) % queries.size()];
        const auto t0 = std::chrono::steady_clock::now();
        const auto res = idx.search(q, opts);
        const auto t1 = std::chrono::steady_clock::now();
        total_hits += res.size();
        samples_us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    const auto bench_end = std::chrono::steady_clock::now();
    const double total_s = std::chrono::duration<double>(bench_end - bench_start).count();

    std::sort(samples_us.begin(), samples_us.end());
    double sum_us = 0.0;
    for (double s : samples_us) sum_us += s;
    const double avg_us = sum_us / static_cast<double>(samples_us.size());
    const double p50_us = samples_us[samples_us.size() / 2];
    const double p99_us = samples_us[(samples_us.size() * 99) / 100];
    const double qps = total_s > 0.0 ? static_cast<double>(iterations) / total_s : 0.0;

    std::cout << "scout benchmark (" << iterations << " queries over "
              << idx.stats().doc_count << " docs, " << idx.stats().unique_terms << " terms)\n"
              << "  Throughput : " << std::fixed << std::setprecision(0) << qps << " queries/sec\n"
              << "  Avg        : " << std::setprecision(2) << avg_us << " us\n"
              << "  p50        : " << p50_us << " us\n"
              << "  p99        : " << p99_us << " us\n"
              << "  Total hits : " << total_hits << "\n";
    return 0;
}

int cmd_web(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Error: missing search query.\nUsage: igris web <query>\n";
        return 1;
    }
    std::string query;
    for (int i = 2; i < argc; ++i) {
        if (i > 2) query += ' ';
        query += argv[i];
    }
    const auto resp = scout::search_duckduckgo(query);
    if (!resp.error.empty()) {
        std::cerr << "Error: " << resp.error << " (HTTP " << resp.status_code << ")\n";
        return 1;
    }
    std::cout << resp.results.size() << " DuckDuckGo result(s) for \"" << query
              << "\" in " << std::fixed << std::setprecision(1) << resp.elapsed_ms << " ms"
              << " (HTTP " << resp.status_code << ")\n\n";
    for (std::size_t i = 0; i < resp.results.size() && i < 10; ++i) {
        const auto& r = resp.results[i];
        std::cout << "[" << (i + 1) << "] " << r.title << "\n"
                  << "    " << r.url << "\n";
        if (!r.snippet.empty()) {
            std::cout << "    " << r.snippet << "\n";
        }
        std::cout << "\n";
    }
    return 0;
}

int cmd_stats(int argc, char** argv) {
    std::string index_path = kDefaultIndexFile;
    std::size_t top_k = 15;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-i" || arg == "--index") && i + 1 < argc) {
            index_path = argv[++i];
        } else if ((arg == "-n" || arg == "--top") && i + 1 < argc) {
            top_k = static_cast<std::size_t>(std::max(1, std::stoi(argv[++i])));
        } else if (arg == "--no-color") {
            // ignored
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    const auto idx = scout::InvertedIndex::load(index_path);
    const auto st = idx.stats();
    std::cout << "Index file   : " << index_path << "\n"
              << "Documents    : " << st.doc_count << "\n"
              << "Unique terms : " << st.unique_terms << "\n"
              << "Total tokens : " << st.total_tokens << "\n"
              << "Total bytes  : " << st.total_bytes << "\n"
              << "Avg doc len  : " << std::fixed << std::setprecision(1) << st.avg_doc_length << "\n\n"
              << "Top terms by document frequency:\n";
    for (const auto& [term, df] : idx.top_terms(top_k)) {
        std::cout << "  " << std::left << std::setw(20) << term << " " << df << " doc(s)\n";
    }
    return 0;
}

int cmd_mcp() {
    scout::BrowserEngine engine;
    engine.load_state();

    auto find_json_val = [](const std::string& line, const std::string& key) -> std::string {
        const std::string needle = "\"" + key + "\":";
        const auto pos = line.find(needle);
        if (pos == std::string::npos) return "";
        std::size_t i = pos + needle.size();
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= line.size()) return "";
        if (line[i] == '"') {
            ++i;
            std::string out;
            while (i < line.size() && line[i] != '"') {
                if (line[i] == '\\' && i + 1 < line.size()) { out.push_back(line[i + 1]); i += 2; continue; }
                out.push_back(line[i++]);
            }
            return out;
        }
        std::size_t end = i;
        while (end < line.size() && line[end] != ',' && line[end] != '}' && line[end] != ' ') ++end;
        return line.substr(i, end - i);
    };

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.find_first_not_of(" \t\r\n") == std::string::npos) continue;
        const std::string id = find_json_val(line, "id");
        const std::string id_out = id.empty() ? "null" : id;

        if (line.find("\"initialize\"") != std::string::npos) {
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
                      << ",\"result\":{\"protocolVersion\":\"2024-11-05\","
                      << "\"capabilities\":{\"tools\":{}},"
                      << "\"serverInfo\":{\"name\":\"igris-browser\",\"version\":\"0.3.0\"}}}\n"
                      << std::flush;
        } else if (line.find("\"tools/list\"") != std::string::npos) {
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
                      << ",\"result\":{\"tools\":["
                      << "{\"name\":\"igris_navigate\",\"description\":\"Fetch and render a URL with ad-blocking, cookies, and caching.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"}},\"required\":[\"url\"]}},"
                      << "{\"name\":\"igris_search\",\"description\":\"Search the web using DuckDuckGo index.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"}},\"required\":[\"query\"]}},"
                      << "{\"name\":\"igris_bookmarks\",\"description\":\"List saved bookmarks.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_history\",\"description\":\"List persistent browsing history.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_downloads\",\"description\":\"List downloaded/saved pages.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_status\",\"description\":\"Get cache, cookie, and ad-block shield stats.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
                      << "]}}\n" << std::flush;
        } else if (line.find("\"tools/call\"") != std::string::npos) {
            const std::string tool = find_json_val(line, "name");
            std::string text;
            if (tool == "igris_navigate") {
                const std::string url = find_json_val(line, "url");
                const auto r = engine.navigate(url, 88, false, false);
                if (!r.error.empty()) {
                    text = "Error: " + r.error;
                } else {
                    text = r.page.title + "\n" + r.url + "\n\n";
                    for (std::size_t i = 0; i < r.page.lines.size() && i < 120; ++i) {
                        text += r.page.lines[i].text + "\n";
                    }
                }
            } else if (tool == "igris_search") {
                const std::string q = find_json_val(line, "query");
                const auto r = engine.search_web(q, false, false);
                if (!r.error.empty()) {
                    text = "Error: " + r.error;
                } else {
                    for (std::size_t i = 0; i < r.results.size() && i < 10; ++i) {
                        text += "[" + std::to_string(i + 1) + "] " + r.results[i].title + "\n    " +
                                r.results[i].url + "\n    " + r.results[i].snippet + "\n\n";
                    }
                }
            } else if (tool == "igris_bookmarks") {
                for (const auto& b : engine.bookmarks()) text += b.title + " -> " + b.url + "\n";
                if (text.empty()) text = "No bookmarks saved.";
            } else if (tool == "igris_history") {
                for (const auto& h : engine.history()) text += (h.is_url ? "[web] " : "[qry] ") + h.title + " -> " + h.target + "\n";
                if (text.empty()) text = "No history recorded.";
            } else if (tool == "igris_downloads") {
                for (const auto& d : engine.downloads()) text += d.filename + " (" + std::to_string(d.bytes) + " bytes) <- " + d.url + "\n";
                if (text.empty()) text = "No downloads saved.";
            } else if (tool == "igris_status") {
                text = "bookmarks=" + std::to_string(engine.bookmarks().size()) +
                       " history=" + std::to_string(engine.history().size()) +
                       " cookies=" + std::to_string(engine.cookies().size()) +
                       " cached_pages=" + std::to_string(engine.cached_pages()) +
                       " ads_blocked=" + std::to_string(engine.blocked_count());
            } else {
                text = "Unknown tool: " + tool;
            }
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
                      << ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\""
                      << scout::BrowserEngine::json_escape(text) << "\"}]}}\n"
                      << std::flush;
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            return cmd_tui(argc, argv);
        }

        const std::string cmd = argv[1];
        if (cmd == "help" || cmd == "-h" || cmd == "--help") {
            print_usage();
            return 0;
        }
        if (cmd == "-v" || cmd == "--version" || cmd == "version") {
            std::cout << "IGRIS v0.2.0 (One system. Every dependency. Complete control.)\n";
            return 0;
        }
        if (cmd == "install") return igris::pm::cmd_install(argc, argv);
        if (cmd == "uninstall") return igris::pm::cmd_uninstall(argc, argv);
        if (cmd == "upgrade") return igris::pm::cmd_upgrade(argc, argv);
        if (cmd == "list") return igris::pm::cmd_list(argc, argv);
        if (cmd == "info") return igris::pm::cmd_info(argc, argv);
        if (cmd == "outdated") return igris::pm::cmd_outdated(argc, argv);
        if (cmd == "history") return igris::pm::cmd_history(argc, argv);
        if (cmd == "doctor") return igris::pm::cmd_doctor(argc, argv);
        if (cmd == "deps") return igris::pm::cmd_deps(argc, argv);
        if (cmd == "pkg" && argc >= 3 && std::string(argv[2]) == "search") {
            return igris::pm::cmd_pm_search(argc - 1, argv + 1);
        }
        if (cmd == "tui") {
            return cmd_tui(argc, argv);
        }
        if (cmd == "index") {
            return cmd_index(argc, argv);
        }
        if (cmd == "search") {
            return cmd_search(argc, argv);
        }
        if (cmd == "web") {
            return cmd_web(argc, argv);
        }
        if (cmd == "repl") {
            return cmd_repl(argc, argv);
        }
        if (cmd == "stats") {
            return cmd_stats(argc, argv);
        }
        if (cmd == "bench") {
            return cmd_bench(argc, argv);
        }
        if (cmd == "mcp") {
            return scout::run_mcp_server();
        }
        if (cmd == "fetch") {
            if (argc < 3) {
                std::cerr << "Usage: igris fetch <url> [-X VERB] [-H \"K: V\"] [-d body|@file] [-o file] [-i] [-I] [-f] [-s] [-t sec] [--js] [--no-adblock]\n";
                return 1;
            }
            std::string url;
            std::string output_path;
            scout::HttpRequestOptions opts;
            opts.timeout_ms = 30000;
            opts.max_body_bytes = 256 * 1024 * 1024; // 256 MB binary-safe downloads
            opts.apply_adblock = true;
            bool include_headers = false;
            bool head_only = false;
            bool fail_http = false;
            bool silent = false;
            bool render_js = false;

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
                    const int sec = std::max(1, std::stoi(argv[++i]));
                    opts.timeout_ms = sec * 1000;
                } else if (a == "--no-adblock") {
                    opts.apply_adblock = false;
                } else if (a == "--js") {
                    render_js = true;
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

            std::string body_out;
            int status_code = 200;
            double elapsed_ms = 0.0;
            std::string raw_headers;

            if (render_js) {
                const auto hr = scout::fetch_with_headless(url, opts.timeout_ms);
                if (!hr.ok) {
                    std::cerr << "Error: " << hr.error << "\n";
                    return 1;
                }
                body_out = hr.html;
                elapsed_ms = hr.elapsed_ms;
            } else {
                const auto resp = scout::http_request(url, opts);
                if (!resp.error.empty()) {
                    std::cerr << "Error: " << resp.error << "\n";
                    return 1;
                }
                status_code = resp.status_code;
                elapsed_ms = resp.elapsed_ms;
                raw_headers = resp.raw_headers;
                body_out = resp.body;
            }

            if (!output_path.empty()) {
                const auto parent = std::filesystem::path(output_path).parent_path();
                if (!parent.empty()) std::filesystem::create_directories(parent);
                std::ofstream fout(output_path, std::ios::binary | std::ios::trunc);
                if (!fout) {
                    std::cerr << "Error: failed to open output file: " << output_path << "\n";
                    return 1;
                }
                fout.write(body_out.data(), static_cast<std::streamsize>(body_out.size()));
                fout.close();
                if (!silent) {
                    std::cerr << "HTTP " << status_code << " | "
                              << std::fixed << std::setprecision(1) << (static_cast<double>(body_out.size()) / 1024.0) << " KB | "
                              << elapsed_ms << " ms -> " << output_path << "\n";
                }
            } else {
                if (include_headers || head_only) {
                    std::cout << raw_headers;
                    if (!raw_headers.empty() && raw_headers.back() != '\n') std::cout << "\n";
                }
                if (!head_only) {
                    std::cout.write(body_out.data(), static_cast<std::streamsize>(body_out.size()));
                }
                std::cout << std::flush;
                if (!silent && !head_only) {
                    std::cerr << "\n[igris fetch] HTTP " << status_code << " | "
                              << std::fixed << std::setprecision(1) << (static_cast<double>(body_out.size()) / 1024.0) << " KB | "
                              << elapsed_ms << " ms\n";
                }
            }

            if (fail_http && status_code >= 400) return 22;
            return 0;
        }
        if (cmd == "setup") {
            std::cout << "\n=== Igris Manager Setup ===\n\n";
            const auto proto = igris::graphics::detect_graphics_protocol();
            std::cout << "  graphics         [OK]     " << igris::graphics::protocol_name(proto) << "\n";

            auto check_cmd = [](const char* c) { return std::system(c) == 0; };
#ifdef _WIN32
            const bool has_ffmpeg = check_cmd("ffmpeg -version >nul 2>&1");
            const bool has_ffplay = check_cmd("ffplay -version >nul 2>&1");
            const bool has_mpv    = check_cmd("mpv --version >nul 2>&1");
            const char* up = std::getenv("USERPROFILE");
            const std::string local_ytdlp = up ? (std::string(up) + "\\.igris\\bin\\yt-dlp.exe") : "";
            bool has_local_ytdlp = !local_ytdlp.empty() && std::filesystem::exists(local_ytdlp);
            bool has_path_ytdlp = check_cmd("yt-dlp --version >nul 2>&1");
#else
            const bool has_ffmpeg = check_cmd("ffmpeg -version >/dev/null 2>&1");
            const bool has_ffplay = check_cmd("ffplay -version >/dev/null 2>&1");
            const bool has_mpv    = check_cmd("mpv --version >/dev/null 2>&1");
            bool has_local_ytdlp = false;
            bool has_path_ytdlp = check_cmd("yt-dlp --version >/dev/null 2>&1");
#endif
            std::cout << "  ffmpeg           " << (has_ffmpeg ? "[OK]     found\n" : "[MISSING] install via winget/apt/brew\n");
            std::cout << "  ffplay           " << (has_ffplay ? "[OK]     found\n" : "[WARN]   optional external audio/video player\n");
            std::cout << "  mpv              " << (has_mpv    ? "[OK]     found\n" : "[WARN]   optional external player\n");
            std::cout << "  yt-dlp           "
                      << (has_local_ytdlp ? "[OK]     " + local_ytdlp + "\n"
                          : (has_path_ytdlp ? "[OK]     found on PATH\n"
                                            : "[MISSING] downloading standalone yt-dlp...\n"));
#ifdef _WIN32
            if (!has_local_ytdlp && !has_path_ytdlp && !local_ytdlp.empty()) {
                std::filesystem::create_directories(std::filesystem::path(local_ytdlp).parent_path());
                const std::string dl_cmd =
                    "powershell -NoProfile -Command \"Invoke-WebRequest -Uri "
                    "'https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe' "
                    "-OutFile '" + local_ytdlp + "' -UseBasicParsing\"";
                if (std::system(dl_cmd.c_str()) == 0 && std::filesystem::exists(local_ytdlp)) {
                    std::cout << "  yt-dlp           [OK]     installed to " << local_ytdlp << "\n";
                } else {
                    std::cout << "  yt-dlp           [FAIL]   download failed (run: winget install yt-dlp.yt-dlp)\n";
                }
            }
#endif
            std::cout << "\nDone! Run 'igris' to launch, or 'igris play <url|file>' to play video.\n";
            return 0;
        }
        if (cmd == "caps") {
            const auto proto = igris::graphics::detect_graphics_protocol();
            std::cout << "Detected terminal graphics protocol: "
                      << igris::graphics::protocol_name(proto) << "\n";
            return 0;
        }
        if (cmd == "play") {
            if (argc < 3) {
                std::cerr << "Usage: igris play <url|file> [--graphics auto|sixel|kitty|halfblock]\n";
                return 1;
            }
            std::string target = argv[2];
            auto proto = igris::graphics::GraphicsProtocol::Auto;
            for (int i = 3; i < argc; ++i) {
                if (std::string(argv[i]) == "--graphics" && i + 1 < argc) {
                    proto = igris::graphics::parse_protocol(argv[++i]);
                }
            }
            std::string status;
            const bool ok = scout::play_video_in_terminal(target, 100, 30, status, proto);
            std::cout << status << "\n";
            return ok ? 0 : 1;
        }
        if (cmd == "view") {
            if (argc < 3) {
                std::cerr << "Usage: igris view <url>\n";
                return 1;
            }
            const std::string target = scout::normalize_url(argv[2]);
            const std::string obscura = scout::find_obscura_binary();
            if (obscura.empty()) {
                std::cerr << "Obscura binary not found in ~/.igris/bin/obscura.exe\n";
                return 1;
            }
            const std::filesystem::path png_path =
                std::filesystem::temp_directory_path() / "igris_obscura_view.png";
            std::error_code ec;
            std::filesystem::remove(png_path, ec);

            std::cout << "Rendering " << target << " via Obscura (Rust + V8 + CSS)...\n";
#ifdef _WIN32
            std::string cmdline = "\"" + obscura + "\" fetch \"" + target +
                "\" --screenshot \"" + png_path.string() + "\" --timeout 20";
            std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
            mutable_cmd.push_back('\0');
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                               CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                WaitForSingleObject(pi.hProcess, 25000);
                TerminateProcess(pi.hProcess, 0);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
#endif
            if (!std::filesystem::exists(png_path)) {
                std::cerr << "Failed to capture screenshot via Obscura.\n";
                return 1;
            }
            std::ifstream in(png_path, std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
            int cols = 120;
            int rows = 34;
#ifdef _WIN32
            CONSOLE_SCREEN_BUFFER_INFO csbi{};
            if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
                cols = std::max(40, static_cast<int>(csbi.srWindow.Right - csbi.srWindow.Left + 1));
                rows = std::max(14, static_cast<int>(csbi.srWindow.Bottom - csbi.srWindow.Top - 1));
            }
#endif
            int iw = 0, ih = 0;
            const auto lines = scout::decode_image_to_ansi(bytes, cols, rows, iw, ih);
            if (lines.empty()) {
                std::cerr << "Failed to decode rendered PNG into terminal pixels.\n";
                return 1;
            }
            std::cout << "\x1b[2J\x1b[H";
            for (const auto& l : lines) {
                std::cout << l << "\n";
            }
            std::cout << "\x1b[48;2;185;42;56m\x1b[1;38;2;255;255;255m IGRIS VISUAL VIEW ("
                      << iw << "x" << ih << ")  |  " << target
                      << "  |  Press any key to return  \x1b[0m\x1b[K" << std::flush;
#ifdef _WIN32
            (void)_getch();
#else
            (void)std::cin.get();
#endif
            std::cout << "\x1b[0m\n";
            return 0;
        }

        std::cerr << "Unknown command: " << cmd << "\n\n";
        print_usage();
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}
