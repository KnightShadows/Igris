#include "mcp.hpp"
#include "browser_engine.hpp"
#include "headless.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace scout {

namespace {

// Skip ASCII whitespace starting at pos.
std::size_t skip_ws(const std::string& s, std::size_t pos) {
    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) {
        ++pos;
    }
    return pos;
}

// Parse a JSON string literal starting at the opening '"'.
std::string parse_json_string(const std::string& s, std::size_t& pos) {
    std::string out;
    if (pos >= s.size() || s[pos] != '"') return out;
    ++pos;
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < s.size()) {
            char esc = s[pos++];
            switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                default:   out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// Find a JSON key's raw value (string unescaped, or primitive/bool/number token).
// Handles optional whitespace around ':'.
std::string find_json_field(const std::string& json, const std::string& key, bool* found = nullptr) {
    if (found) *found = false;
    const std::string needle = "\"" + key + "\"";
    std::size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        std::size_t after = skip_ws(json, pos + needle.size());
        if (after < json.size() && json[after] == ':') {
            after = skip_ws(json, after + 1);
            if (found) *found = true;
            if (after >= json.size()) return "";
            if (json[after] == '"') {
                return parse_json_string(json, after);
            }
            std::size_t end = after;
            while (end < json.size() &&
                   json[end] != ',' && json[end] != '}' && json[end] != ']' &&
                   !std::isspace(static_cast<unsigned char>(json[end]))) {
                ++end;
            }
            return json.substr(after, end - after);
        }
        pos += needle.size();
    }
    return "";
}

// Extract the substring of a JSON object value for a given key (e.g. "arguments").
std::string extract_json_object(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    std::size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        std::size_t after = skip_ws(json, pos + needle.size());
        if (after < json.size() && json[after] == ':') {
            after = skip_ws(json, after + 1);
            if (after < json.size() && json[after] == '{') {
                int depth = 0;
                bool in_str = false;
                for (std::size_t i = after; i < json.size(); ++i) {
                    char c = json[i];
                    if (in_str) {
                        if (c == '\\') { ++i; continue; }
                        if (c == '"') in_str = false;
                    } else {
                        if (c == '"') in_str = true;
                        else if (c == '{') ++depth;
                        else if (c == '}') {
                            --depth;
                            if (depth == 0) {
                                return json.substr(after, i - after + 1);
                            }
                        }
                    }
                }
            }
            break;
        }
        pos += needle.size();
    }
    return "{}";
}

// Extract JSON-RPC id preserving quoting if it is a string id.
std::string extract_rpc_id(const std::string& json, bool& has_id) {
    has_id = false;
    const std::string needle = "\"id\"";
    std::size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        std::size_t after = skip_ws(json, pos + needle.size());
        if (after < json.size() && json[after] == ':') {
            after = skip_ws(json, after + 1);
            if (after >= json.size()) return "null";
            has_id = true;
            if (json[after] == '"') {
                const std::string val = parse_json_string(json, after);
                return "\"" + BrowserEngine::json_escape(val) + "\"";
            }
            std::size_t end = after;
            while (end < json.size() &&
                   json[end] != ',' && json[end] != '}' &&
                   !std::isspace(static_cast<unsigned char>(json[end]))) {
                ++end;
            }
            return json.substr(after, end - after);
        }
        pos += needle.size();
    }
    return "";
}

std::string sanitize_cli_arg(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '"' || c == '\r' || c == '\n' || c == '`') continue;
        out.push_back(c);
    }
    return out;
}

std::string run_obscura_eval(const std::string& url, const std::string& script, bool& ok) {
    ok = false;
    const std::string obscura = find_obscura_binary();
    if (obscura.empty()) {
        return "Error: obscura.exe not found in ~/.igris/bin/";
    }
    const std::string safe_url = sanitize_cli_arg(url);
    const std::string safe_js = sanitize_cli_arg(script);
    if (safe_url.rfind("http://", 0) != 0 && safe_url.rfind("https://", 0) != 0) {
        return "Error: only http/https URLs are supported.";
    }
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr, h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) {
        return "Error: failed to create pipe.";
    }
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);
    HANDLE h_nul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = h_write;
    si.hStdError = (h_nul != INVALID_HANDLE_VALUE) ? h_nul : h_write;

    std::string cmd = "\"" + obscura + "\" fetch \"" + safe_url +
        "\" --eval \"" + safe_js + "\" --timeout 20";
    std::vector<char> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back('\0');

    PROCESS_INFORMATION pi{};
    const BOOL launched = CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(h_write);
    if (h_nul != INVALID_HANDLE_VALUE) CloseHandle(h_nul);
    if (!launched) {
        CloseHandle(h_read);
        return "Error: failed to launch obscura.exe.";
    }

    std::string output;
    char buf[4096];
    DWORD got = 0;
    while (output.size() < 262144 &&
           ReadFile(h_read, buf, sizeof(buf) - 1, &got, nullptr) && got > 0) {
        output.append(buf, got);
    }
    WaitForSingleObject(pi.hProcess, 22000);
    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(h_read);
    ok = true;
    return output;
#else
    (void)safe_js;
    return "Error: igris_eval_js subprocess currently implemented on Windows.";
#endif
}

std::string run_screenshot_capture(const std::string& url, const std::string& out_path, bool& ok) {
    ok = false;
    const std::string safe_url = sanitize_cli_arg(url);
    if (safe_url.rfind("http://", 0) != 0 && safe_url.rfind("https://", 0) != 0) {
        return "Error: only http/https URLs are supported.";
    }
    const std::filesystem::path target_path = out_path.empty()
        ? (std::filesystem::temp_directory_path() / "igris_mcp_screenshot.png")
        : std::filesystem::path(out_path);
    std::error_code ec;
    std::filesystem::remove(target_path, ec);

#ifdef _WIN32
    auto run_hidden = [](const std::string& cmdline, DWORD wait_ms) {
        std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
        mutable_cmd.push_back('\0');
        HANDLE h_nul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
        si.wShowWindow = SW_HIDE;
        if (h_nul != INVALID_HANDLE_VALUE) {
            si.hStdOutput = h_nul;
            si.hStdError = h_nul;
        }
        PROCESS_INFORMATION pi{};
        if (CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr,
                           h_nul != INVALID_HANDLE_VALUE ? TRUE : FALSE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, wait_ms);
            TerminateProcess(pi.hProcess, 0);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (h_nul != INVALID_HANDLE_VALUE) CloseHandle(h_nul);
    };

    const std::string chrome = find_headless_browser();
    if (!chrome.empty()) {
        const std::filesystem::path prof =
            std::filesystem::temp_directory_path() / "igris_mcp_chrome_prof";
        std::filesystem::create_directories(prof, ec);
        const std::string cmd = "\"" + chrome +
            "\" --headless --user-data-dir=\"" + prof.string() +
            "\" --disable-gpu --no-first-run --disable-extensions --hide-scrollbars"
            " --window-size=1280,720 --screenshot=\"" + target_path.string() +
            "\" \"" + safe_url + "\"";
        run_hidden(cmd, 15000);
    }
    if (!std::filesystem::exists(target_path)) {
        const std::string obscura = find_obscura_binary();
        if (!obscura.empty()) {
            const std::string cmd = "\"" + obscura + "\" fetch \"" + safe_url +
                "\" --screenshot \"" + target_path.string() + "\" --timeout 20";
            run_hidden(cmd, 22000);
        }
    }
    if (std::filesystem::exists(target_path)) {
        const auto sz = std::filesystem::file_size(target_path, ec);
        ok = true;
        return "Screenshot saved to " + target_path.string() + " (" + std::to_string(sz) + " bytes)";
    }
    return "Error: failed to capture screenshot via headless Chrome or Obscura.";
#else
    (void)target_path;
    return "Error: igris_screenshot subprocess currently implemented on Windows.";
#endif
}

void send_tool_result(const std::string& id_out, const std::string& text, bool is_error) {
    std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
              << ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\""
              << BrowserEngine::json_escape(text)
              << "\"}],\"isError\":" << (is_error ? "true" : "false") << "}}\n"
              << std::flush;
}

void send_rpc_error(const std::string& id_out, int code, const std::string& message) {
    std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
              << ",\"error\":{\"code\":" << code
              << ",\"message\":\"" << BrowserEngine::json_escape(message) << "\"}}\n"
              << std::flush;
}

} // namespace

int run_mcp_server() {
    BrowserEngine engine;
    engine.load_state();

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.find_first_not_of(" \t\r\n") == std::string::npos) continue;

        bool has_id = false;
        const std::string id_out = extract_rpc_id(line, has_id);
        const std::string method = find_json_field(line, "method");

        // Notifications have no id and MUST NOT receive a response.
        if (!has_id) continue;

        if (method == "initialize") {
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
                      << ",\"result\":{\"protocolVersion\":\"2024-11-05\","
                      << "\"capabilities\":{\"tools\":{}},"
                      << "\"serverInfo\":{\"name\":\"igris-manager\",\"version\":\"1.2.0\"}}}\n"
                      << std::flush;
        } else if (method == "ping") {
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out << ",\"result\":{}}\n" << std::flush;
        } else if (method == "tools/list") {
            std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_out
                      << ",\"result\":{\"tools\":["
                      << "{\"name\":\"igris_navigate\",\"description\":\"Fetch and render a webpage (auto-upgrades JS SPAs via Obscura V8/Chromium) returning title, HTTP metadata, text, and numbered links.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"},\"force_fresh\":{\"type\":\"boolean\"}},\"required\":[\"url\"]}},"
                      << "{\"name\":\"igris_links\",\"description\":\"Extract all hyperlinks from a webpage as numbered [index] text -> url entries.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"}},\"required\":[\"url\"]}},"
                      << "{\"name\":\"igris_search\",\"description\":\"Search the web using DuckDuckGo and return titles, URLs, and snippets.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"query\":{\"type\":\"string\"}},\"required\":[\"query\"]}},"
                      << "{\"name\":\"igris_eval_js\",\"description\":\"Execute JavaScript on a live webpage using Obscura (Rust + V8) and return the result.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"},\"script\":{\"type\":\"string\"}},\"required\":[\"url\",\"script\"]}},"
                      << "{\"name\":\"igris_screenshot\",\"description\":\"Capture a 1280x720 rendered PNG screenshot of a webpage using headless Chrome/Edge or Obscura.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"},\"output_path\":{\"type\":\"string\"}},\"required\":[\"url\"]}},"
                      << "{\"name\":\"igris_save_page\",\"description\":\"Save/download a rendered webpage into local downloads/ and record it in SQLite.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"}},\"required\":[\"url\"]}},"
                      << "{\"name\":\"igris_bookmark_toggle\",\"description\":\"Add or remove a persistent SQLite bookmark.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\"},\"url\":{\"type\":\"string\"}},\"required\":[\"url\"]}},"
                      << "{\"name\":\"igris_bookmarks\",\"description\":\"List saved persistent bookmarks.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_history\",\"description\":\"List persistent browsing history.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_downloads\",\"description\":\"List saved/downloaded pages.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_cookies\",\"description\":\"List stored browser cookies.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
                      << "{\"name\":\"igris_status\",\"description\":\"Get cache, cookie, ad-block shield, and JS engine status.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
                      << "]}}\n" << std::flush;
        } else if (method == "tools/call") {
            const std::string tool = find_json_field(line, "name");
            const std::string args = extract_json_object(line, "arguments");
            std::string text;
            bool is_error = false;

            if (tool == "igris_navigate") {
                const std::string url = find_json_field(args, "url");
                const bool force = (find_json_field(args, "force_fresh") == "true");
                if (url.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required argument: url");
                    continue;
                }
                const auto r = engine.navigate(url, 88, force, false);
                if (!r.error.empty()) {
                    text = "Error: " + r.error;
                    is_error = true;
                } else {
                    text = r.page.title + "\n" + r.url +
                           "\nHTTP " + std::to_string(r.status_code) +
                           " | " + std::to_string(r.bytes) + " bytes | " +
                           std::to_string(static_cast<int>(r.elapsed_ms)) + " ms | " +
                           std::to_string(r.page.links.size()) + " links\n\n";
                    for (std::size_t i = 0; i < r.page.lines.size() && i < 200; ++i) {
                        text += r.page.lines[i].text + "\n";
                    }
                }
            } else if (tool == "igris_links") {
                const std::string url = find_json_field(args, "url");
                if (url.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required argument: url");
                    continue;
                }
                const auto r = engine.navigate(url, 88, false, false);
                if (!r.error.empty()) {
                    text = "Error: " + r.error;
                    is_error = true;
                } else {
                    for (std::size_t i = 0; i < r.page.links.size() && i < 150; ++i) {
                        const auto& l = r.page.links[i];
                        text += "[" + std::to_string(l.index) + "] " + l.text + " -> " + l.url + "\n";
                    }
                    if (text.empty()) text = "No links found.";
                }
            } else if (tool == "igris_search") {
                const std::string q = find_json_field(args, "query");
                if (q.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required argument: query");
                    continue;
                }
                const auto r = engine.search_web(q, false, false);
                if (!r.error.empty()) {
                    text = "Error: " + r.error;
                    is_error = true;
                } else {
                    for (std::size_t i = 0; i < r.results.size() && i < 12; ++i) {
                        text += "[" + std::to_string(i + 1) + "] " + r.results[i].title + "\n    " +
                                r.results[i].url + "\n    " + r.results[i].snippet + "\n\n";
                    }
                }
            } else if (tool == "igris_eval_js") {
                const std::string url = find_json_field(args, "url");
                const std::string script = find_json_field(args, "script");
                if (url.empty() || script.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required arguments: url and script");
                    continue;
                }
                bool ok = false;
                text = run_obscura_eval(url, script, ok);
                is_error = !ok;
            } else if (tool == "igris_screenshot") {
                const std::string url = find_json_field(args, "url");
                const std::string out_path = find_json_field(args, "output_path");
                if (url.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required argument: url");
                    continue;
                }
                bool ok = false;
                text = run_screenshot_capture(url, out_path, ok);
                is_error = !ok;
            } else if (tool == "igris_save_page") {
                const std::string url = find_json_field(args, "url");
                if (url.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required argument: url");
                    continue;
                }
                const auto r = engine.navigate(url, 88, false, false);
                if (!r.error.empty()) {
                    text = "Error: " + r.error;
                    is_error = true;
                } else {
                    const auto d = engine.save_page(r.page.title, r.url, r.page);
                    text = "Saved " + d.filename + " (" + std::to_string(d.bytes) + " bytes)";
                }
            } else if (tool == "igris_bookmark_toggle") {
                const std::string url = find_json_field(args, "url");
                const std::string title = find_json_field(args, "title");
                if (url.empty()) {
                    send_rpc_error(id_out, -32602, "Missing required argument: url");
                    continue;
                }
                const bool added = engine.toggle_bookmark(title.empty() ? url : title, url);
                text = added ? ("Bookmarked " + url) : ("Removed bookmark " + url);
            } else if (tool == "igris_bookmarks") {
                for (const auto& b : engine.bookmarks()) text += b.title + " -> " + b.url + "\n";
                if (text.empty()) text = "No bookmarks saved.";
            } else if (tool == "igris_history") {
                for (const auto& h : engine.history()) {
                    text += (h.is_url ? "[web] " : "[qry] ") + h.title + " -> " + h.target + "\n";
                }
                if (text.empty()) text = "No history recorded.";
            } else if (tool == "igris_downloads") {
                for (const auto& d : engine.downloads()) {
                    text += d.filename + " (" + std::to_string(d.bytes) + " bytes) <- " + d.url + "\n";
                }
                if (text.empty()) text = "No downloads saved.";
            } else if (tool == "igris_cookies") {
                for (const auto& c : engine.cookies()) {
                    text += c.host + ": " + c.name + "=" + c.value + "\n";
                }
                if (text.empty()) text = "No cookies stored.";
            } else if (tool == "igris_status") {
                text = "bookmarks=" + std::to_string(engine.bookmarks().size()) +
                       " history=" + std::to_string(engine.history().size()) +
                       " cookies=" + std::to_string(engine.cookies().size()) +
                       " cached_pages=" + std::to_string(engine.cached_pages()) +
                       " ads_blocked=" + std::to_string(engine.blocked_count()) +
                       " js_engine=" + headless_engine_name();
            } else {
                send_rpc_error(id_out, -32601, "Unknown tool: " + tool);
                continue;
            }
            send_tool_result(id_out, text, is_error);
        } else {
            send_rpc_error(id_out, -32601, "Method not found: " + method);
        }
    }
    return 0;
}

} // namespace scout
