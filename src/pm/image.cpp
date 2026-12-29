#include "image.hpp"
#include "safe_bridge.hpp"
#include "../net.hpp"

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

namespace igris::pm {

namespace {

struct ImageHit {
    std::string title;
    std::string url;
    std::string mime;
    int width = 0;
    int height = 0;
};

std::string url_encode(const std::string& s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        }
    }
    return out;
}

std::string json_esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) out.push_back(' ');
                else out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

std::string unescape_json_str(const std::string& s, std::size_t& pos) {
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
                case 'n':  out.push_back(' '); break;
                case 'r':  break;
                case 't':  out.push_back(' '); break;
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
                        else out.push_back('_');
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

std::string find_str_in(const std::string& s, std::size_t start, std::size_t end, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    std::size_t p = start;
    while (p < end) {
        p = s.find(needle, p);
        if (p == std::string::npos || p >= end) return "";
        std::size_t i = p + needle.size();
        while (i < end && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i < end && s[i] == ':') {
            ++i;
            while (i < end && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            if (i < end && s[i] == '"') {
                return unescape_json_str(s, i);
            }
        }
        p += needle.size();
    }
    return "";
}

int find_int_in(const std::string& s, std::size_t start, std::size_t end, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    std::size_t p = start;
    while (p < end) {
        p = s.find(needle, p);
        if (p == std::string::npos || p >= end) return 0;
        std::size_t i = p + needle.size();
        while (i < end && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i < end && s[i] == ':') {
            ++i;
            while (i < end && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            std::size_t j = i;
            while (j < end && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
            if (j > i) {
                try { return std::stoi(s.substr(i, j - i)); } catch (...) { return 0; }
            }
        }
        p += needle.size();
    }
    return 0;
}

bool is_supported_image_mime(const std::string& mime) {
    return mime == "image/jpeg" || mime == "image/png" ||
           mime == "image/webp" || mime == "image/gif";
}

std::vector<ImageHit> parse_commons_json(const std::string& body, int limit) {
    std::vector<ImageHit> out;
    const auto pages_key = body.find("\"pages\"");
    if (pages_key == std::string::npos) return out;
    const auto pages_open = body.find('{', pages_key);
    if (pages_open == std::string::npos) return out;

    // Walk top-level page objects inside "pages": { "12345": { ... }, ... }
    std::size_t i = pages_open + 1;
    bool in_str = false;
    while (i < body.size() && static_cast<int>(out.size()) < limit) {
        const char c = body[i];
        if (in_str) {
            if (c == '\\' && i + 1 < body.size()) { i += 2; continue; }
            if (c == '"') in_str = false;
            ++i;
            continue;
        }
        if (c == '"') { in_str = true; ++i; continue; }
        if (c == '}') break;
        if (c == '{') {
            const std::size_t obj_start = i;
            int depth = 0;
            bool obj_str = false;
            std::size_t j = i;
            while (j < body.size()) {
                const char ch = body[j];
                if (obj_str) {
                    if (ch == '\\' && j + 1 < body.size()) { j += 2; continue; }
                    if (ch == '"') obj_str = false;
                } else {
                    if (ch == '"') obj_str = true;
                    else if (ch == '{') ++depth;
                    else if (ch == '}') {
                        --depth;
                        if (depth == 0) break;
                    }
                }
                ++j;
            }
            const std::size_t obj_end = std::min(j + 1, body.size());
            ImageHit hit;
            hit.title = find_str_in(body, obj_start, obj_end, "title");
            hit.mime = find_str_in(body, obj_start, obj_end, "mime");
            hit.url = find_str_in(body, obj_start, obj_end, "url");
            hit.width = find_int_in(body, obj_start, obj_end, "width");
            hit.height = find_int_in(body, obj_start, obj_end, "height");
            if (hit.title.rfind("File:", 0) == 0) hit.title = hit.title.substr(5);
            if (!hit.url.empty() && is_supported_image_mime(hit.mime) && igris::safe::validate_url(hit.url)) {
                out.push_back(std::move(hit));
            }
            i = obj_end;
            continue;
        }
        ++i;
    }
    return out;
}

std::vector<ImageHit> parse_openverse_json(const std::string& body, int limit) {
    std::vector<ImageHit> out;
    const auto res_key = body.find("\"results\"");
    if (res_key == std::string::npos) return out;
    const auto arr_open = body.find('[', res_key);
    if (arr_open == std::string::npos) return out;

    std::size_t i = arr_open + 1;
    while (i < body.size() && static_cast<int>(out.size()) < limit) {
        const char c = body[i];
        if (c == ']') break;
        if (c == '{') {
            const std::size_t obj_start = i;
            int depth = 0;
            bool in_str = false;
            std::size_t j = i;
            while (j < body.size()) {
                const char ch = body[j];
                if (in_str) {
                    if (ch == '\\' && j + 1 < body.size()) { j += 2; continue; }
                    if (ch == '"') in_str = false;
                } else {
                    if (ch == '"') in_str = true;
                    else if (ch == '{') ++depth;
                    else if (ch == '}') {
                        --depth;
                        if (depth == 0) break;
                    }
                }
                ++j;
            }
            const std::size_t obj_end = std::min(j + 1, body.size());
            ImageHit hit;
            hit.title = find_str_in(body, obj_start, obj_end, "title");
            hit.url = find_str_in(body, obj_start, obj_end, "url");
            hit.width = find_int_in(body, obj_start, obj_end, "width");
            hit.height = find_int_in(body, obj_start, obj_end, "height");
            if (!hit.url.empty() && igris::safe::validate_url(hit.url)) {
                out.push_back(std::move(hit));
            }
            i = obj_end;
            continue;
        }
        ++i;
    }
    return out;
}

std::string filename_from_hit(const ImageHit& hit, std::size_t index) {
    const auto q = hit.url.find_first_of("?#");
    const std::string clean = (q == std::string::npos) ? hit.url : hit.url.substr(0, q);
    const auto slash = clean.find_last_of('/');
    std::string raw = (slash == std::string::npos) ? "" : clean.substr(slash + 1);
    if (raw.empty()) {
        raw = !hit.title.empty() ? hit.title : ("image_" + std::to_string(index + 1));
    }
    // Decode common %20 so filenames look clean on disk
    std::string decoded;
    decoded.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 2 < raw.size() &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            const int val = std::stoi(raw.substr(i + 1, 2), nullptr, 16);
            decoded.push_back(static_cast<char>(val));
            i += 2;
        } else {
            decoded.push_back(raw[i]);
        }
    }
    return igris::safe::sanitize_filename(decoded);
}

int parse_limit(const std::string& s) {
    try {
        std::size_t idx = 0;
        const int v = std::stoi(s, &idx);
        if (idx != s.size() || v < 1) return -1;
        return std::min(v, 50);
    } catch (...) {
        return -1;
    }
}

int download_hits(const std::vector<ImageHit>& hits, const std::string& out_dir) {
    std::error_code dir_ec;
    std::filesystem::create_directories(out_dir, dir_ec);
    if (dir_ec) {
        std::cerr << "Error: cannot create output directory '" << out_dir << "': " << dir_ec.message() << "\n";
        return 1;
    }

    std::unordered_set<std::string> used;
    std::vector<std::pair<ImageHit, std::filesystem::path>> jobs;
    jobs.reserve(hits.size());
    for (std::size_t i = 0; i < hits.size(); ++i) {
        std::string fname = filename_from_hit(hits[i], i);
        if (used.count(fname) > 0) {
            const std::filesystem::path p(fname);
            const std::string stem = p.stem().string();
            const std::string ext = p.extension().string();
            int n = 2;
            do {
                fname = stem + "_" + std::to_string(n++) + ext;
            } while (used.count(fname) > 0);
        }
        used.insert(fname);
        jobs.emplace_back(hits[i], std::filesystem::path(out_dir) / fname);
    }

    constexpr std::size_t kMaxWorkers = 4;
    const std::size_t workers = std::min(kMaxWorkers, jobs.size());
    std::atomic<std::size_t> next_idx{0};
    std::atomic<int> ok_count{0};
    std::vector<std::future<void>> futs;
    futs.reserve(workers);
    for (std::size_t w = 0; w < workers; ++w) {
        futs.push_back(std::async(std::launch::async, [&]() {
            while (true) {
                const std::size_t idx = next_idx.fetch_add(1);
                if (idx >= jobs.size()) break;
                const auto& [hit, dest] = jobs[idx];
                const std::string part = dest.string() + ".igris.part";
                std::ofstream fout(part, std::ios::binary | std::ios::trunc);
                if (!fout) {
                    std::cerr << "  [FAIL] Cannot write: " << dest.string() << "\n";
                    continue;
                }
                scout::HttpRequestOptions opts;
                opts.timeout_ms = 30000;
                opts.max_body_bytes = 64 * 1024 * 1024;
                opts.apply_adblock = true;
                opts.on_chunk = [&fout](const char* data, std::size_t n) -> bool {
                    fout.write(data, static_cast<std::streamsize>(n));
                    return !fout.fail();
                };
                const auto r = scout::http_request(hit.url, opts);
                fout.close();
                if (!r.ok() || fout.fail()) {
                    std::error_code rm_ec;
                    std::filesystem::remove(part, rm_ec);
                    std::cerr << "  [FAIL] " << dest.filename().string() << " ("
                              << (r.error.empty() ? ("HTTP " + std::to_string(r.status_code)) : r.error) << ")\n";
                    continue;
                }
                std::error_code ren_ec;
                std::filesystem::rename(part, dest, ren_ec);
                if (ren_ec) {
                    std::filesystem::remove(dest, ren_ec);
                    ren_ec.clear();
                    std::filesystem::rename(part, dest, ren_ec);
                }
                if (ren_ec) {
                    std::error_code rm_ec;
                    std::filesystem::remove(part, rm_ec);
                    std::cerr << "  [FAIL] Rename failed: " << dest.string() << "\n";
                    continue;
                }
                const double kb = static_cast<double>(r.bytes_received) / 1024.0;
                std::cout << "  [OK] " << dest.string()
                          << " (" << std::fixed << std::setprecision(1) << kb << " KB, "
                          << hit.width << "x" << hit.height << ")\n";
                ok_count.fetch_add(1);
            }
        }));
    }
    for (auto& f : futs) f.get();
    const int ok = ok_count.load();
    std::cout << "Downloaded " << ok << "/" << hits.size() << " image(s) -> " << out_dir << "\n";
    return (ok == static_cast<int>(hits.size())) ? 0 : 1;
}

} // namespace

int cmd_image(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage:\n"
                  << "  igris image search <query> [--limit N] [--json] [--download] [--out <dir>]\n"
                  << "  igris image download <query> [--limit N] [--out <dir>]\n";
        return 1;
    }

    const std::string sub = argv[2];
    const bool is_search = (sub == "search");
    const bool is_download = (sub == "download" || sub == "get" || sub == "dl");
    if (!is_search && !is_download) {
        std::cerr << "Unknown image subcommand '" << sub << "'. Use: search, download\n";
        return 1;
    }

    std::string query;
    int limit = 5;
    bool json = false;
    bool do_download = is_download;
    std::string out_dir = "images";

    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "--limit" || a == "-n") && i + 1 < argc) {
            const int v = parse_limit(argv[++i]);
            if (v < 0) {
                std::cerr << "Error: invalid --limit value (use 1-50).\n";
                return 1;
            }
            limit = v;
        } else if (a == "--json") {
            json = true;
        } else if (a == "--download" || a == "-d") {
            do_download = true;
        } else if ((a == "--out" || a == "-o") && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (!a.empty() && a.front() == '-') {
            std::cerr << "Unknown option: " << a << "\n";
            return 1;
        } else {
            if (!query.empty()) query.push_back(' ');
            query += a;
        }
    }

    if (query.empty()) {
        std::cerr << "Error: missing image search query.\n";
        return 1;
    }

    // Request extra candidates since some search hits may be PDF/SVG/DjVu.
    const int fetch_limit = std::min(50, limit * 3);
    const std::string api_url =
        "https://commons.wikimedia.org/w/api.php?action=query&generator=search"
        "&gsrnamespace=6&gsrsearch=" + url_encode(query) + "+filetype:bitmap"
        "&gsrlimit=" + std::to_string(fetch_limit) +
        "&prop=imageinfo&iiprop=url|size|mime&format=json";

    scout::HttpRequestOptions opts;
    opts.timeout_ms = 15000;
    opts.apply_adblock = true;
    opts.max_body_bytes = 4 * 1024 * 1024;
    opts.extra_headers.emplace_back("Accept: application/json");

    const auto resp = scout::http_request(api_url, opts);
    std::vector<ImageHit> hits;
    if (resp.ok() && resp.body.find("\"error\"") == std::string::npos) {
        hits = parse_commons_json(resp.body, limit);
    }
    // Automatic fallback to Openverse when Wikimedia Commons is busy/empty.
    if (hits.empty()) {
        const std::string ov_url =
            "https://api.openverse.org/v1/images/?q=" + url_encode(query) +
            "&page_size=" + std::to_string(limit);
        const auto ov_resp = scout::http_request(ov_url, opts);
        if (ov_resp.ok()) {
            hits = parse_openverse_json(ov_resp.body, limit);
        }
    }
    if (hits.empty()) {
        if (!resp.ok()) {
            std::cerr << "Error: image search failed ("
                      << (resp.error.empty() ? ("HTTP " + std::to_string(resp.status_code)) : resp.error)
                      << ")\n";
        } else if (resp.body.find("\"error\"") != std::string::npos) {
            const std::string info = find_str_in(resp.body, 0, resp.body.size(), "info");
            std::cerr << "Error: image search API returned an error: "
                      << (info.empty() ? "temporarily unavailable" : info) << "\n";
        } else {
            std::cout << "No images found for '" << query << "'.\n";
        }
        return 1;
    }

    if (json) {
        std::cout << "[";
        for (std::size_t i = 0; i < hits.size(); ++i) {
            if (i > 0) std::cout << ",";
            const auto& h = hits[i];
            std::cout << "{\"title\":\"" << json_esc(h.title)
                      << "\",\"url\":\"" << json_esc(h.url)
                      << "\",\"mime\":\"" << json_esc(h.mime)
                      << "\",\"width\":" << h.width
                      << ",\"height\":" << h.height << "}";
        }
        std::cout << "]\n";
        if (!do_download) return 0;
        std::cerr << "Downloading " << hits.size() << " image(s) for '" << query << "'...\n";
        return download_hits(hits, out_dir);
    } else if (!do_download) {
        std::cout << "Images for '" << query << "' (" << hits.size() << "):\n"
                  << std::string(78, '-') << "\n";
        for (std::size_t i = 0; i < hits.size(); ++i) {
            const auto& h = hits[i];
            std::cout << "  " << (i + 1) << ". " << h.title
                      << " (" << h.width << "x" << h.height << ")\n"
                      << "     " << h.url << "\n";
        }
        std::cout << "\nTip: download them with:\n"
                  << "  igris image download \"" << query << "\" --limit " << limit << " --out " << out_dir << "\n";
        return 0;
    }

    std::cout << "Downloading " << hits.size() << " image(s) for '" << query << "'...\n";
    return download_hits(hits, out_dir);
}

} // namespace igris::pm
