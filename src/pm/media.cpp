#include "media.hpp"
#include "process.hpp"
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

struct MediaHit {
    std::string title;
    std::string url;
    std::string mime;
    std::uint64_t size_bytes = 0;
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
                default:   out.push_back(e); break;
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

std::uint64_t find_u64_in(const std::string& s, std::size_t start, std::size_t end, const std::string& key) {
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
                try { return std::stoull(s.substr(i, j - i)); } catch (...) { return 0; }
            }
        }
        p += needle.size();
    }
    return 0;
}

std::string decode_percent(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 2 < raw.size() &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
            const int val = std::stoi(raw.substr(i + 1, 2), nullptr, 16);
            out.push_back(static_cast<char>(val));
            i += 2;
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string filename_from_url(const std::string& url, const std::string& fallback) {
    const auto q = url.find_first_of("?#");
    const std::string clean = (q == std::string::npos) ? url : url.substr(0, q);
    const auto slash = clean.find_last_of('/');
    std::string raw = (slash == std::string::npos) ? "" : clean.substr(slash + 1);
    if (raw.empty()) raw = fallback;
    return igris::safe::sanitize_filename(decode_percent(raw));
}

bool is_http_url(const std::string& s) {
    if (s.size() < 7) return false;
    std::string prefix = s.substr(0, 8);
    for (char& c : prefix) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return prefix.rfind("http://", 0) == 0 || prefix.rfind("https://", 0) == 0;
}

bool is_direct_video_url(const std::string& url) {
    const auto q = url.find_first_of("?#");
    std::string low = (q == std::string::npos) ? url : url.substr(0, q);
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const char* ext : {".mp4", ".webm", ".mkv", ".mov", ".ogv", ".avi"}) {
        const std::string_view sv(ext);
        if (low.size() >= sv.size() && low.compare(low.size() - sv.size(), sv.size(), sv) == 0) {
            return true;
        }
    }
    return false;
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

bool stream_download_atomic(const std::string& url,
                            const std::filesystem::path& dest,
                            std::size_t max_bytes,
                            std::size_t& bytes_out,
                            std::string& err_out) {
    bytes_out = 0;
    err_out.clear();
    if (!igris::safe::validate_url(url)) {
        err_out = "Rejected unsafe URL: " + url;
        return false;
    }
    const auto parent = dest.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    const std::string part = dest.string() + ".igris.part";
    std::ofstream fout(part, std::ios::binary | std::ios::trunc);
    if (!fout) {
        err_out = "Cannot open file for writing: " + part;
        return false;
    }
    scout::HttpRequestOptions opts;
    opts.timeout_ms = 60000;
    opts.max_body_bytes = max_bytes;
    opts.apply_adblock = true;
    opts.on_chunk = [&fout](const char* data, std::size_t n) -> bool {
        fout.write(data, static_cast<std::streamsize>(n));
        return !fout.fail();
    };
    const auto r = scout::http_request(url, opts);
    fout.close();
    if (!r.ok() || fout.fail()) {
        std::error_code rm_ec;
        std::filesystem::remove(part, rm_ec);
        err_out = !r.error.empty() ? r.error : (fout.fail() ? "Disk write failed" : ("HTTP " + std::to_string(r.status_code)));
        return false;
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
        err_out = "Failed to finalize file: " + ren_ec.message();
        return false;
    }
    bytes_out = r.bytes_received;
    return true;
}

int download_media_hits(const std::vector<MediaHit>& hits,
                        const std::string& out_dir,
                        const char* default_ext,
                        std::size_t max_bytes) {
    std::error_code dir_ec;
    std::filesystem::create_directories(out_dir, dir_ec);
    if (dir_ec) {
        std::cerr << "Error: cannot create output directory '" << out_dir << "': " << dir_ec.message() << "\n";
        return 1;
    }

    std::unordered_set<std::string> used;
    std::vector<std::pair<MediaHit, std::filesystem::path>> jobs;
    jobs.reserve(hits.size());
    for (std::size_t i = 0; i < hits.size(); ++i) {
        std::string fallback = (hits[i].title.empty() ? ("file_" + std::to_string(i + 1)) : hits[i].title) + default_ext;
        std::string fname = filename_from_url(hits[i].url, fallback);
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
                std::size_t bytes = 0;
                std::string err;
                if (!stream_download_atomic(hit.url, dest, max_bytes, bytes, err)) {
                    std::cerr << "  [FAIL] " << dest.filename().string() << " (" << err << ")\n";
                    continue;
                }
                const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
                std::cout << "  [OK] " << dest.string()
                          << " (" << std::fixed << std::setprecision(2) << mb << " MB)\n";
                ok_count.fetch_add(1);
            }
        }));
    }
    for (auto& f : futs) f.get();
    const int ok = ok_count.load();
    std::cout << "Downloaded " << ok << "/" << hits.size() << " file(s) -> " << out_dir << "\n";
    return (ok == static_cast<int>(hits.size())) ? 0 : 1;
}

std::vector<MediaHit> search_commons_filetype(const std::string& query, const char* filetype, int limit) {
    std::vector<MediaHit> out;
    const int fetch_limit = std::min(50, limit * 2);
    const std::string api_url =
        "https://commons.wikimedia.org/w/api.php?action=query&generator=search"
        "&gsrnamespace=6&gsrsearch=" + url_encode(query) + "+filetype:" + filetype +
        "&gsrlimit=" + std::to_string(fetch_limit) +
        "&prop=imageinfo&iiprop=url|size|mime&format=json";
    scout::HttpRequestOptions opts;
    opts.timeout_ms = 15000;
    opts.apply_adblock = true;
    opts.max_body_bytes = 4 * 1024 * 1024;
    opts.extra_headers.emplace_back("Accept: application/json");

    const auto resp = scout::http_request(api_url, opts);
    if (!resp.ok() || resp.body.find("\"error\"") != std::string::npos) return out;

    const auto pages_key = resp.body.find("\"pages\"");
    if (pages_key == std::string::npos) return out;
    const auto pages_open = resp.body.find('{', pages_key);
    if (pages_open == std::string::npos) return out;

    std::size_t i = pages_open + 1;
    bool in_str = false;
    while (i < resp.body.size() && static_cast<int>(out.size()) < limit) {
        const char c = resp.body[i];
        if (in_str) {
            if (c == '\\' && i + 1 < resp.body.size()) { i += 2; continue; }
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
            while (j < resp.body.size()) {
                const char ch = resp.body[j];
                if (obj_str) {
                    if (ch == '\\' && j + 1 < resp.body.size()) { j += 2; continue; }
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
            const std::size_t obj_end = std::min(j + 1, resp.body.size());
            MediaHit hit;
            hit.title = find_str_in(resp.body, obj_start, obj_end, "title");
            hit.mime = find_str_in(resp.body, obj_start, obj_end, "mime");
            hit.url = find_str_in(resp.body, obj_start, obj_end, "url");
            hit.size_bytes = find_u64_in(resp.body, obj_start, obj_end, "size");
            if (hit.title.rfind("File:", 0) == 0) hit.title = hit.title.substr(5);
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

// Fallback PDF search via arXiv public API (always fast, zero API key, direct PDFs).
std::vector<MediaHit> search_arxiv_pdfs(const std::string& query, int limit) {
    std::vector<MediaHit> out;
    const std::string api_url =
        "https://export.arxiv.org/api/query?search_query=all:" + url_encode(query) +
        "&start=0&max_results=" + std::to_string(limit);
    scout::HttpRequestOptions opts;
    opts.timeout_ms = 15000;
    opts.apply_adblock = true;
    opts.max_body_bytes = 4 * 1024 * 1024;
    const auto resp = scout::http_request(api_url, opts);
    if (!resp.ok()) return out;

    std::size_t pos = 0;
    while (static_cast<int>(out.size()) < limit) {
        const auto e_start = resp.body.find("<entry>", pos);
        if (e_start == std::string::npos) break;
        const auto e_end = resp.body.find("</entry>", e_start);
        if (e_end == std::string::npos) break;

        MediaHit hit;
        hit.mime = "application/pdf";
        // <id>http://arxiv.org/abs/2301.00001v1</id> -> https://arxiv.org/pdf/2301.00001v1.pdf
        const auto id_s = resp.body.find("<id>", e_start);
        const auto id_e = (id_s == std::string::npos) ? std::string::npos : resp.body.find("</id>", id_s);
        if (id_s != std::string::npos && id_e != std::string::npos && id_e < e_end) {
            std::string raw_id = resp.body.substr(id_s + 4, id_e - (id_s + 4));
            const auto abs_pos = raw_id.find("/abs/");
            if (abs_pos != std::string::npos) {
                hit.url = "https://arxiv.org/pdf/" + raw_id.substr(abs_pos + 5) + ".pdf";
            }
        }
        const auto t_s = resp.body.find("<title>", e_start);
        const auto t_e = (t_s == std::string::npos) ? std::string::npos : resp.body.find("</title>", t_s);
        if (t_s != std::string::npos && t_e != std::string::npos && t_e < e_end) {
            std::string raw_t = resp.body.substr(t_s + 7, t_e - (t_s + 7));
            std::string t;
            bool last_space = true;
            for (char c : raw_t) {
                if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
                    if (!last_space) { t.push_back(' '); last_space = true; }
                } else {
                    t.push_back(c);
                    last_space = false;
                }
            }
            while (!t.empty() && t.back() == ' ') t.pop_back();
            hit.title = std::move(t);
        }
        if (!hit.url.empty() && igris::safe::validate_url(hit.url)) {
            out.push_back(std::move(hit));
        }
        pos = e_end + 8;
    }
    return out;
}

void print_hits(const std::vector<MediaHit>& hits, const char* label, const std::string& query, bool json) {
    if (json) {
        std::cout << "[";
        for (std::size_t i = 0; i < hits.size(); ++i) {
            if (i > 0) std::cout << ",";
            const auto& h = hits[i];
            std::cout << "{\"title\":\"" << json_esc(h.title)
                      << "\",\"url\":\"" << json_esc(h.url)
                      << "\",\"mime\":\"" << json_esc(h.mime)
                      << "\",\"size_bytes\":" << h.size_bytes << "}";
        }
        std::cout << "]\n";
        return;
    }
    std::cout << label << " for '" << query << "' (" << hits.size() << "):\n"
              << std::string(78, '-') << "\n";
    for (std::size_t i = 0; i < hits.size(); ++i) {
        const auto& h = hits[i];
        std::cout << "  " << (i + 1) << ". " << h.title;
        if (h.size_bytes > 0) {
            const double mb = static_cast<double>(h.size_bytes) / (1024.0 * 1024.0);
            std::cout << " (" << std::fixed << std::setprecision(2) << mb << " MB)";
        }
        std::cout << "\n     " << h.url << "\n";
    }
}

} // namespace

int cmd_pdf(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage:\n"
                  << "  igris pdf search <query> [--limit N] [--json] [--download] [--out <dir>]\n"
                  << "  igris pdf download <query|url> [--limit N] [--out <dir>]\n";
        return 1;
    }
    const std::string sub = argv[2];
    const bool is_search = (sub == "search");
    const bool is_download = (sub == "download" || sub == "get" || sub == "dl");
    if (!is_search && !is_download) {
        std::cerr << "Unknown pdf subcommand '" << sub << "'. Use: search, download\n";
        return 1;
    }

    std::string target;
    int limit = 5;
    bool json = false;
    bool do_download = is_download;
    std::string out_dir = "pdfs";

    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "--limit" || a == "-n") && i + 1 < argc) {
            const int v = parse_limit(argv[++i]);
            if (v < 0) { std::cerr << "Error: invalid --limit (use 1-50).\n"; return 1; }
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
            if (!target.empty()) target.push_back(' ');
            target += a;
        }
    }
    if (target.empty()) {
        std::cerr << "Error: missing PDF query or URL.\n";
        return 1;
    }

    // Direct PDF URL download
    if (is_download && is_http_url(target)) {
        const std::filesystem::path dest = std::filesystem::path(out_dir) / filename_from_url(target, "document.pdf");
        std::size_t bytes = 0;
        std::string err;
        std::cout << "Downloading PDF from " << target << "...\n";
        if (!stream_download_atomic(target, dest, 256 * 1024 * 1024, bytes, err)) {
            std::cerr << "  [FAIL] " << err << "\n";
            return 1;
        }
        std::cout << "  [OK] " << dest.string() << " (" << std::fixed << std::setprecision(2)
                  << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << " MB)\n";
        return 0;
    }

    auto hits = search_commons_filetype(target, "pdf", limit);
    if (hits.empty()) {
        hits = search_arxiv_pdfs(target, limit);
    }
    if (hits.empty()) {
        std::cout << "No PDFs found for '" << target << "'.\n";
        return 1;
    }

    if (json || !do_download) {
        print_hits(hits, "PDFs", target, json);
        if (!do_download) {
            std::cout << "\nTip: igris pdf download \"" << target << "\" --limit " << limit << " --out " << out_dir << "\n";
            return 0;
        }
        if (json) return download_media_hits(hits, out_dir, ".pdf", 256 * 1024 * 1024);
    }

    std::cout << "Downloading " << hits.size() << " PDF(s) for '" << target << "'...\n";
    return download_media_hits(hits, out_dir, ".pdf", 256 * 1024 * 1024);
}

int cmd_video(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage:\n"
                  << "  igris video search <query> [--limit N] [--json] [--download] [--out <dir>]\n"
                  << "  igris video download <url|query> [--limit N] [--out <dir>] [--audio]\n";
        return 1;
    }
    const std::string sub = argv[2];
    const bool is_search = (sub == "search");
    const bool is_download = (sub == "download" || sub == "get" || sub == "dl");
    if (!is_search && !is_download) {
        std::cerr << "Unknown video subcommand '" << sub << "'. Use: search, download\n";
        return 1;
    }

    std::string target;
    int limit = 5;
    bool json = false;
    bool do_download = is_download;
    bool audio_only = false;
    std::string out_dir = "videos";

    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "--limit" || a == "-n") && i + 1 < argc) {
            const int v = parse_limit(argv[++i]);
            if (v < 0) { std::cerr << "Error: invalid --limit (use 1-50).\n"; return 1; }
            limit = v;
        } else if (a == "--json") {
            json = true;
        } else if (a == "--download" || a == "-d") {
            do_download = true;
        } else if (a == "--audio" || a == "-a") {
            audio_only = true;
        } else if ((a == "--out" || a == "-o") && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (!a.empty() && a.front() == '-') {
            std::cerr << "Unknown option: " << a << "\n";
            return 1;
        } else {
            if (!target.empty()) target.push_back(' ');
            target += a;
        }
    }
    if (target.empty()) {
        std::cerr << "Error: missing video URL or query.\n";
        return 1;
    }

    // URL download path
    if (is_download && is_http_url(target)) {
        if (!igris::safe::validate_url(target)) {
            std::cerr << "Error: rejected unsafe URL: " << target << "\n";
            return 1;
        }
        if (is_direct_video_url(target) && !audio_only) {
            const std::filesystem::path dest = std::filesystem::path(out_dir) / filename_from_url(target, "video.mp4");
            std::size_t bytes = 0;
            std::string err;
            std::cout << "Streaming video from " << target << "...\n";
            if (!stream_download_atomic(target, dest, 512 * 1024 * 1024, bytes, err)) {
                std::cerr << "  [FAIL] " << err << "\n";
                return 1;
            }
            std::cout << "  [OK] " << dest.string() << " (" << std::fixed << std::setprecision(2)
                      << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << " MB)\n";
            return 0;
        }
        // Platform URL (YouTube, X, Reddit, etc.) -> delegate to yt-dlp
        std::error_code dir_ec;
        std::filesystem::create_directories(out_dir, dir_ec);
        std::vector<std::string> args = {"-P", out_dir};
        if (audio_only) {
            args.emplace_back("-x");
            args.emplace_back("--audio-format");
            args.emplace_back("mp3");
        }
        args.push_back(target);
        const auto pr = run_process("yt-dlp", args, 600000);
        if (!pr.launched) {
            std::cerr << "Error: yt-dlp is required for platform video URLs (YouTube, X, etc.).\n"
                      << "Install it with: igris install yt-dlp.yt-dlp\n";
            return 1;
        }
        if (!pr.stdout_text.empty()) std::cout << pr.stdout_text;
        if (!pr.stderr_text.empty()) std::cerr << pr.stderr_text;
        return pr.exit_code;
    }

    auto hits = search_commons_filetype(target, "video", limit);
    if (hits.empty()) {
        std::cout << "No videos found for '" << target << "'.\n";
        return 1;
    }

    if (json || !do_download) {
        print_hits(hits, "Videos", target, json);
        if (!do_download) {
            std::cout << "\nTip: igris video download \"" << target << "\" --limit " << limit << " --out " << out_dir << "\n";
            return 0;
        }
        if (json) return download_media_hits(hits, out_dir, ".webm", 512 * 1024 * 1024);
    }

    std::cout << "Downloading " << hits.size() << " video(s) for '" << target << "'...\n";
    return download_media_hits(hits, out_dir, ".webm", 512 * 1024 * 1024);
}

} // namespace igris::pm
