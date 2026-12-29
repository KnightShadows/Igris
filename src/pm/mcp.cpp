#include "mcp.hpp"
#include "db.hpp"
#include "deps.hpp"
#include "process.hpp"
#include "safe_bridge.hpp"
#include "../net.hpp"

#include <cctype>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace igris::pm {

namespace {

std::string json_esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xF]);
                    out.push_back(kHex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string unescape_json_string(const std::string& s, std::size_t& pos) {
    std::string out;
    if (pos >= s.size() || s[pos] != '"') return out;
    ++pos;
    while (pos < s.size()) {
        const char c = s[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < s.size()) {
            const char e = s[pos++];
            switch (e) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u':
                    if (pos + 4 <= s.size()) {
                        unsigned int cp = 0;
                        bool ok = true;
                        for (int k = 0; k < 4; ++k) {
                            const char h = s[pos + k];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                            else { ok = false; break; }
                        }
                        if (ok && cp < 0x80) out.push_back(static_cast<char>(cp));
                        else out.push_back('?');
                        pos += 4;
                    }
                    break;
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::size_t find_key_value_pos(const std::string& json, const std::string& key, bool top_level_only = false) {
    const std::string needle = "\"" + key + "\"";
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (in_str) {
            if (c == '\\' && i + 1 < json.size()) {
                ++i;
                continue;
            }
            if (c == '"') in_str = false;
            continue;
        }
        if (c == '{' || c == '[') {
            ++depth;
            continue;
        }
        if (c == '}' || c == ']') {
            --depth;
            continue;
        }
        if (c == '"') {
            const bool depth_ok = !top_level_only || depth == 1;
            if (depth_ok && json.compare(i, needle.size(), needle) == 0) {
                std::size_t after = i + needle.size();
                while (after < json.size() && std::isspace(static_cast<unsigned char>(json[after]))) ++after;
                if (after < json.size() && json[after] == ':') {
                    ++after;
                    while (after < json.size() && std::isspace(static_cast<unsigned char>(json[after]))) ++after;
                    return after;
                }
            }
            in_str = true;
        }
    }
    return std::string::npos;
}

std::string json_get_string(const std::string& json, const std::string& key, bool top_level_only = false) {
    std::size_t pos = find_key_value_pos(json, key, top_level_only);
    if (pos == std::string::npos || pos >= json.size() || json[pos] != '"') return "";
    return unescape_json_string(json, pos);
}

bool json_get_bool(const std::string& json, const std::string& key, bool fallback = false) {
    const std::size_t pos = find_key_value_pos(json, key);
    if (pos == std::string::npos) return fallback;
    if (json.compare(pos, 4, "true") == 0) return true;
    if (json.compare(pos, 5, "false") == 0) return false;
    return fallback;
}

int json_get_int(const std::string& json, const std::string& key, int fallback = 0) {
    const std::size_t pos = find_key_value_pos(json, key);
    if (pos == std::string::npos) return fallback;
    std::size_t end = pos;
    if (end < json.size() && json[end] == '-') ++end;
    while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end]))) ++end;
    if (end == pos) return fallback;
    try {
        return std::stoi(json.substr(pos, end - pos));
    } catch (...) {
        return fallback;
    }
}

// Extract raw JSON id token (number, string, or null) for JSON-RPC responses.
std::string json_get_id_raw(const std::string& json) {
    const std::size_t pos = find_key_value_pos(json, "id", true);
    if (pos == std::string::npos || pos >= json.size()) return "null";
    if (json[pos] == '"') {
        std::size_t end = pos + 1;
        while (end < json.size()) {
            if (json[end] == '\\' && end + 1 < json.size()) { end += 2; continue; }
            if (json[end] == '"') { ++end; break; }
            ++end;
        }
        return json.substr(pos, end - pos);
    }
    std::size_t end = pos;
    while (end < json.size() && json[end] != ',' && json[end] != '}' &&
           !std::isspace(static_cast<unsigned char>(json[end]))) {
        ++end;
    }
    const std::string tok = json.substr(pos, end - pos);
    return tok.empty() ? "null" : tok;
}

// Extract the JSON object slice for "arguments": { ... }
std::string json_get_object(const std::string& json, const std::string& key, bool top_level_only = false) {
    const std::size_t pos = find_key_value_pos(json, key, top_level_only);
    if (pos == std::string::npos || pos >= json.size() || json[pos] != '{') return "{}";
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = pos; i < json.size(); ++i) {
        const char c = json[i];
        if (in_str) {
            if (c == '\\' && i + 1 < json.size()) { ++i; continue; }
            if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') in_str = true;
        else if (c == '{') ++depth;
        else if (c == '}') {
            --depth;
            if (depth == 0) return json.substr(pos, i - pos + 1);
        }
    }
    return "{}";
}

std::string self_exe_path() {
#ifdef _WIN32
    char buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return std::string(buf, n);
#endif
    return "igris";
}

void write_rpc_result(const std::string& id_raw, const std::string& result_json) {
    // MCP stdio transport requires one JSON-RPC message per line.
    std::string one_line;
    one_line.reserve(result_json.size());
    bool in_str = false;
    for (std::size_t i = 0; i < result_json.size(); ++i) {
        const char c = result_json[i];
        if (in_str) {
            one_line.push_back(c);
            if (c == '\\' && i + 1 < result_json.size()) {
                one_line.push_back(result_json[++i]);
            } else if (c == '"') {
                in_str = false;
            }
        } else {
            if (c == '"') in_str = true;
            if (c != '\n' && c != '\r') one_line.push_back(c);
        }
    }
    std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
              << ",\"result\":" << one_line << "}\n" << std::flush;
}

void write_rpc_error(const std::string& id_raw, int code, const std::string& message) {
    std::cout << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
              << ",\"error\":{\"code\":" << code
              << ",\"message\":\"" << json_esc(message) << "\"}}\n" << std::flush;
}

void write_tool_text(const std::string& id_raw, const std::string& text, bool is_error = false) {
    std::ostringstream oss;
    oss << "{\"content\":[{\"type\":\"text\",\"text\":\"" << json_esc(text) << "\"}]";
    if (is_error) oss << ",\"isError\":true";
    oss << "}";
    write_rpc_result(id_raw, oss.str());
}

std::string tools_list_json() {
    return R"({
  "tools": [
    {
      "name": "igris_search",
      "description": "Search packages across WinGet, Scoop, Chocolatey, and optionally GitHub.",
      "inputSchema": {
        "type": "object",
        "properties": {
          "query": { "type": "string", "description": "Package name or keyword to search for." },
          "online": { "type": "boolean", "description": "Also search GitHub releases online." }
        },
        "required": ["query"]
      }
    },
    {
      "name": "igris_list",
      "description": "List installed packages (all WinGet packages or IGRIS-tracked only).",
      "inputSchema": {
        "type": "object",
        "properties": {
          "igris_only": { "type": "boolean", "description": "Only show packages tracked in IGRIS DB." }
        }
      }
    },
    {
      "name": "igris_outdated",
      "description": "List installed packages with available upgrades as JSON.",
      "inputSchema": { "type": "object", "properties": {} }
    },
    {
      "name": "igris_install",
      "description": "Install a package by name or exact WinGet ID via IGRIS.",
      "inputSchema": {
        "type": "object",
        "properties": {
          "package": { "type": "string", "description": "Package alias or exact ID (e.g. Git.Git)." },
          "version": { "type": "string", "description": "Optional specific version to install." }
        },
        "required": ["package"]
      }
    },
    {
      "name": "igris_uninstall",
      "description": "Uninstall a package via IGRIS while preserving shared system runtimes.",
      "inputSchema": {
        "type": "object",
        "properties": {
          "package": { "type": "string", "description": "Package name or ID to uninstall." }
        },
        "required": ["package"]
      }
    },
    {
      "name": "igris_doctor",
      "description": "Check Windows admin status, WinGet, Rust safety core, SQLite DB, and detected runtimes.",
      "inputSchema": { "type": "object", "properties": {} }
    },
    {
      "name": "igris_deps_check",
      "description": "List detected shared runtimes and their reference counts.",
      "inputSchema": { "type": "object", "properties": {} }
    },
    {
      "name": "igris_env_doctor",
      "description": "Audit User and System PATH for broken and duplicate entries.",
      "inputSchema": { "type": "object", "properties": {} }
    },
    {
      "name": "igris_sys",
      "description": "Run Windows system inspection commands (info, disk, ports, ps, services, startup, ip).",
      "inputSchema": {
        "type": "object",
        "properties": {
          "subcommand": {
            "type": "string",
            "enum": ["info", "disk", "ports", "ps", "services", "startup", "ip"],
            "description": "System subcommand to execute."
          },
          "filter": { "type": "string", "description": "Optional case-insensitive filter text." }
        },
        "required": ["subcommand"]
      }
    },
    {
      "name": "igris_fetch",
      "description": "Perform an HTTP/HTTPS request using IGRIS native WinHTTP/libcurl engine.",
      "inputSchema": {
        "type": "object",
        "properties": {
          "url": { "type": "string", "description": "HTTP or HTTPS URL to request." },
          "method": { "type": "string", "description": "HTTP method (default: GET)." },
          "timeout_sec": { "type": "integer", "description": "Timeout in seconds (1-120, default: 20)." },
          "no_adblock": { "type": "boolean", "description": "Disable built-in ad/tracker blocklist." }
        },
        "required": ["url"]
      }
    },
    {
      "name": "igris_hash",
      "description": "Compute SHA-256 checksum of a local file using the Rust igris-safe core.",
      "inputSchema": {
        "type": "object",
        "properties": {
          "path": { "type": "string", "description": "Path to the file to hash." }
        },
        "required": ["path"]
      }
    }
  ]
})";
}

void run_cli_tool(const std::string& id_raw, const std::vector<std::string>& cli_args, int timeout_ms = 120000) {
    const auto pr = run_process(self_exe_path(), cli_args, timeout_ms);
    if (!pr.launched) {
        write_tool_text(id_raw, "Failed to launch igris: " + pr.error, true);
        return;
    }
    std::string out = strip_ansi(pr.stdout_text);
    const std::string err = strip_ansi(pr.stderr_text);
    if (!err.empty()) {
        if (!out.empty() && out.back() != '\n') out.push_back('\n');
        out += err;
    }
    if (out.empty()) {
        out = (pr.exit_code == 0) ? "OK" : ("Command exited with code " + std::to_string(pr.exit_code));
    }
    write_tool_text(id_raw, out, pr.exit_code != 0);
}

bool is_disallowed_mcp_install_target(const std::string& pkg) {
    if (pkg.empty() || pkg.front() == '-') return true;
    std::string low = pkg;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (low.rfind("http://", 0) == 0 || low.rfind("https://", 0) == 0) return true;
    if (low.find('/') != std::string::npos || low.find('\\') != std::string::npos ||
        low.find(':') != std::string::npos || low.find(' ') != std::string::npos) {
        return true;
    }
    for (const char* ext : {".exe", ".msi", ".zip", ".ps1", ".msix", ".appx"}) {
        const std::string_view sv(ext);
        if (low.size() >= sv.size() && low.compare(low.size() - sv.size(), sv.size(), sv) == 0) {
            return true;
        }
    }
    return false;
}

bool is_private_or_local_host(const std::string& url) {
    const std::string host = scout::extract_host(url);
    if (host.empty()) return true;
    if (host == "localhost" || host == "0.0.0.0" || host == "::1" || host == "[::1]") return true;
    if (host.size() > 6 && host.compare(host.size() - 6, 6, ".local") == 0) return true;
    if (host.rfind("127.", 0) == 0 || host.rfind("10.", 0) == 0 ||
        host.rfind("169.254.", 0) == 0 || host.rfind("192.168.", 0) == 0) {
        return true;
    }
    if (host.rfind("172.", 0) == 0) {
        const auto dot = host.find('.', 4);
        if (dot != std::string::npos) {
            try {
                const int second = std::stoi(host.substr(4, dot - 4));
                if (second >= 16 && second <= 31) return true;
            } catch (...) {}
        }
    }
    return false;
}

void handle_tool_call(const std::string& id_raw, const std::string& params) {
    const std::string name = json_get_string(params, "name");
    const std::string args = json_get_object(params, "arguments");

    if (name == "igris_search") {
        const std::string q = json_get_string(args, "query");
        if (q.empty()) { write_tool_text(id_raw, "Missing required argument: query", true); return; }
        std::vector<std::string> cmd = {"search", q, "--json"};
        if (json_get_bool(args, "online", false)) cmd.emplace_back("--online");
        run_cli_tool(id_raw, cmd, 60000);
        return;
    }
    if (name == "igris_list") {
        std::vector<std::string> cmd = {"list", "--json"};
        if (json_get_bool(args, "igris_only", false)) cmd.emplace_back("--igris-only");
        run_cli_tool(id_raw, cmd, 45000);
        return;
    }
    if (name == "igris_outdated") {
        run_cli_tool(id_raw, {"outdated", "--json"}, 60000);
        return;
    }
    if (name == "igris_install") {
        const std::string pkg = json_get_string(args, "package");
        if (pkg.empty()) { write_tool_text(id_raw, "Missing required argument: package", true); return; }
        if (is_disallowed_mcp_install_target(pkg)) {
            write_tool_text(id_raw, "Rejected: igris_install via MCP only accepts package names or WinGet IDs (URLs and file paths are blocked).", true);
            return;
        }
        std::vector<std::string> cmd = {"install", pkg, "--quiet"};
        const std::string ver = json_get_string(args, "version");
        if (!ver.empty()) {
            if (ver.front() == '-') {
                write_tool_text(id_raw, "Invalid version argument.", true);
                return;
            }
            cmd.emplace_back("--version");
            cmd.push_back(ver);
        }
        run_cli_tool(id_raw, cmd, 300000);
        return;
    }
    if (name == "igris_uninstall") {
        const std::string pkg = json_get_string(args, "package");
        if (pkg.empty()) { write_tool_text(id_raw, "Missing required argument: package", true); return; }
        run_cli_tool(id_raw, {"uninstall", pkg}, 180000);
        return;
    }
    if (name == "igris_doctor") {
        run_cli_tool(id_raw, {"doctor"}, 30000);
        return;
    }
    if (name == "igris_deps_check") {
        run_cli_tool(id_raw, {"deps", "check"}, 30000);
        return;
    }
    if (name == "igris_env_doctor") {
        run_cli_tool(id_raw, {"env", "doctor"}, 20000);
        return;
    }
    if (name == "igris_sys") {
        const std::string sub = json_get_string(args, "subcommand");
        if (sub != "info" && sub != "disk" && sub != "ports" && sub != "ps" &&
            sub != "services" && sub != "startup" && sub != "ip") {
            write_tool_text(id_raw, "Invalid or disallowed sys subcommand: " + sub, true);
            return;
        }
        std::vector<std::string> cmd = {"sys", sub};
        const std::string filter = json_get_string(args, "filter");
        if (!filter.empty()) cmd.push_back(filter);
        run_cli_tool(id_raw, cmd, 30000);
        return;
    }
    if (name == "igris_fetch") {
        std::string url = json_get_string(args, "url");
        if (url.empty()) { write_tool_text(id_raw, "Missing required argument: url", true); return; }
        url = scout::normalize_url(url);
        if (!igris::safe::validate_url(url)) {
            write_tool_text(id_raw, "Rejected unsafe URL: " + url, true);
            return;
        }
        if (is_private_or_local_host(url)) {
            write_tool_text(id_raw, "Rejected: igris_fetch via MCP blocks localhost and private network addresses.", true);
            return;
        }
        scout::HttpRequestOptions opts;
        const std::string method = json_get_string(args, "method");
        if (!method.empty()) opts.method = method;
        int sec = json_get_int(args, "timeout_sec", 20);
        if (sec < 1) sec = 1;
        if (sec > 120) sec = 120;
        opts.timeout_ms = sec * 1000;
        opts.apply_adblock = !json_get_bool(args, "no_adblock", false);
        opts.max_body_bytes = 512 * 1024;
        const auto resp = scout::http_request(url, opts);
        if (!resp.error.empty()) {
            write_tool_text(id_raw, "HTTP error: " + resp.error, true);
            return;
        }
        std::ostringstream oss;
        oss << "HTTP " << resp.status_code << " (" << resp.elapsed_ms << " ms)\n\n" << resp.body;
        write_tool_text(id_raw, oss.str(), resp.status_code >= 400);
        return;
    }
    if (name == "igris_hash") {
        const std::string path = json_get_string(args, "path");
        if (path.empty()) { write_tool_text(id_raw, "Missing required argument: path", true); return; }
        std::string hex;
        if (!igris::safe::sha256_file(path, hex)) {
            write_tool_text(id_raw, "Failed to hash file (ensure igris_safe.dll is available and path exists): " + path, true);
            return;
        }
        write_tool_text(id_raw, hex + "  " + path, false);
        return;
    }

    write_rpc_error(id_raw, -32601, "Unknown tool: " + name);
}

} // namespace

int cmd_mcp(int argc, char** argv) {
    (void)argc; (void)argv;
    std::string line;
    while (std::getline(std::cin, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty()) continue;

        const std::string method = json_get_string(line, "method", true);
        const std::string id_raw = json_get_id_raw(line);
        const bool is_notification = (find_key_value_pos(line, "id", true) == std::string::npos);

        if (method == "initialize") {
            const std::string res =
                "{\"protocolVersion\":\"2024-11-05\","
                "\"capabilities\":{\"tools\":{}},"
                "\"serverInfo\":{\"name\":\"igris\",\"version\":\"2.2.0\"}}";
            write_rpc_result(id_raw, res);
            continue;
        }
        if (method == "notifications/initialized" || method == "initialized") {
            continue;
        }
        if (method == "ping") {
            write_rpc_result(id_raw, "{}");
            continue;
        }
        if (method == "tools/list") {
            write_rpc_result(id_raw, tools_list_json());
            continue;
        }
        if (method == "tools/call") {
            const std::string params = json_get_object(line, "params", true);
            handle_tool_call(id_raw, params);
            continue;
        }
        if (!is_notification) {
            write_rpc_error(id_raw, -32601, "Method not found: " + method);
        }
    }
    return 0;
}

} // namespace igris::pm
