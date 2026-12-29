#include "net.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#endif

namespace scout {

namespace {

std::wstring utf8_to_wide(const std::string& s) {
#ifdef _WIN32
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
#else
    return std::wstring(s.begin(), s.end());
#endif
}

std::string wide_to_utf8(const std::wstring& w) {
#ifdef _WIN32
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
#else
    return std::string(w.begin(), w.end());
#endif
}

bool starts_with_ci(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) return false;
    }
    return true;
}

std::string trim_sv(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

const std::array<std::string_view, 20>& blocked_domains() {
    static const std::array<std::string_view, 20> kBlocked = {
        "doubleclick.net", "googlesyndication.com", "googleadservices.com",
        "google-analytics.com", "googletagmanager.com", "adservice.google.com",
        "ads.yahoo.com", "adnxs.com", "criteo.com", "taboola.com",
        "outbrain.com", "scorecardresearch.com", "quantserve.com",
        "hotjar.com", "mixpanel.com", "segment.io", "amplitude.com",
        "facebook.net", "connect.facebook.net", "analytics.tiktok.com"
    };
    return kBlocked;
}

#ifdef _WIN32
HINTERNET get_shared_session() {
    static HINTERNET session = []() -> HINTERNET {
        HINTERNET h = WinHttpOpen(
            L"IGRIS/0.2.0 (+https://github.com/KnightShadows/Igris)",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (h) {
            DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(h, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
            DWORD max_conns = 32;
            WinHttpSetOption(h, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &max_conns, sizeof(max_conns));
#ifdef WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL
            DWORD http_proto = WINHTTP_PROTOCOL_FLAG_HTTP2;
            WinHttpSetOption(h, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &http_proto, sizeof(http_proto));
#endif
        }
        return h;
    }();
    return session;
}
#else
CURL* get_shared_curl() {
    static thread_local CURL* handle = []() -> CURL* {
        CURL* c = curl_easy_init();
        return c;
    }();
    if (handle) curl_easy_reset(handle);
    return handle;
}
#endif

} // namespace

bool looks_like_url(std::string_view input) {
    const std::string s = trim_sv(input);
    if (s.empty() || s.find(' ') != std::string::npos || s.front() == '"' || s.front() == '-') return false;
    if (starts_with_ci(s, "http://") || starts_with_ci(s, "https://") || starts_with_ci(s, "igris://")) return true;
    if (starts_with_ci(s, "localhost") && (s.size() == 9 || s[9] == ':' || s[9] == '/')) return true;
    if (s.back() == '*') return false;
    const auto dot = s.find('.');
    if (dot != std::string::npos && dot > 0 && dot + 2 < s.size()) {
        const auto slash = s.find('/');
        if (slash == std::string::npos || dot < slash) {
            const std::size_t tld_start = s.rfind('.', slash == std::string::npos ? s.size() - 1 : slash - 1) + 1;
            const std::size_t tld_end = slash == std::string::npos ? s.size() : slash;
            const auto colon = s.find(':', tld_start);
            const std::size_t end = (colon != std::string::npos && colon < tld_end) ? colon : tld_end;
            if (end > tld_start && end - tld_start >= 2) {
                for (std::size_t i = tld_start; i < end; ++i) {
                    if (!std::isalpha(static_cast<unsigned char>(s[i]))) return false;
                }
                return true;
            }
        }
    }
    return false;
}

std::string normalize_url(std::string_view input) {
    std::string s = trim_sv(input);
    if (s.empty()) return s;
    if (starts_with_ci(s, "http://") || starts_with_ci(s, "https://") || starts_with_ci(s, "igris://")) {
        return s;
    }
    if (starts_with_ci(s, "localhost")) return "http://" + s;
    return "https://" + s;
}

std::string extract_host(std::string_view url) {
    const std::string u = normalize_url(url);
    const auto scheme_end = u.find("://");
    const std::size_t start = (scheme_end == std::string::npos) ? 0 : (scheme_end + 3);
    const std::size_t auth_end = u.find_first_of("/?#", start);
    const std::string authority = (auth_end == std::string::npos)
                                      ? u.substr(start)
                                      : u.substr(start, auth_end - start);
    const auto at = authority.rfind('@');
    const std::string host_port = (at == std::string::npos) ? authority : authority.substr(at + 1);
    std::string host;
    if (!host_port.empty() && host_port.front() == '[') {
        const auto close = host_port.find(']');
        host = (close == std::string::npos) ? host_port : host_port.substr(0, close + 1);
    } else {
        const auto colon = host_port.find(':');
        host = (colon == std::string::npos) ? host_port : host_port.substr(0, colon);
    }
    for (char& c : host) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return host;
}

std::string resolve_url(std::string_view base_url, std::string_view href) {
    std::string h = trim_sv(href);
    if (h.empty()) return "";
    if (starts_with_ci(h, "http://") || starts_with_ci(h, "https://")) return h;
    if (h.size() >= 2 && h[0] == '/' && h[1] == '/') {
        return (starts_with_ci(base_url, "http://") ? "http:" : "https:") + h;
    }
    if (h.front() == '#' || starts_with_ci(h, "javascript:") || starts_with_ci(h, "mailto:")) return "";
    const std::string b(base_url);
    if (h.front() == '?') {
        const auto q = b.find_first_of("?#");
        return ((q == std::string::npos) ? b : b.substr(0, q)) + h;
    }
    const auto scheme_end = b.find("://");
    if (scheme_end == std::string::npos) return h;
    const auto path_start = b.find('/', scheme_end + 3);
    const std::string origin = (path_start == std::string::npos) ? b : b.substr(0, path_start);
    if (h.front() == '/') return origin + h;
    if (path_start == std::string::npos) return origin + "/" + h;
    const auto last_slash = b.rfind('/');
    const std::string dir = (last_slash != std::string::npos && last_slash >= path_start)
                                ? b.substr(0, last_slash + 1) : (origin + "/");
    return dir + h;
}

bool is_blocked_url(std::string_view url) {
    const std::string host = extract_host(url);
    if (host.empty()) return false;
    for (std::string_view d : blocked_domains()) {
        if (host == d) return true;
        if (host.size() > d.size() &&
            host.compare(host.size() - d.size(), d.size(), d) == 0 &&
            host[host.size() - d.size() - 1] == '.') {
            return true;
        }
    }
    return false;
}

HttpResponse http_request(const std::string& raw_url, const HttpRequestOptions& opts) {
    HttpResponse resp;
    const auto t0 = std::chrono::steady_clock::now();
    const std::string url = normalize_url(raw_url);
    resp.final_url = url;

    if (opts.apply_adblock && is_blocked_url(url)) {
        resp.blocked = true;
        resp.error = "Blocked by Igris Shield (ad/tracker domain)";
        return resp;
    }

#ifndef _WIN32
    CURL* curl = get_shared_curl();
    if (!curl) {
        resp.error = "Failed to initialize IGRIS HTTP engine.";
        return resp;
    }

    struct CurlCtx {
        HttpResponse* resp = nullptr;
        std::size_t max_bytes = 4 * 1024 * 1024;
        const std::function<bool(const char*, std::size_t)>* on_chunk = nullptr;
        bool aborted = false;
    } ctx{&resp, opts.max_body_bytes > 0 ? opts.max_body_bytes : (4 * 1024 * 1024),
          opts.on_chunk ? &opts.on_chunk : nullptr, false};

    auto write_cb = +[](char* ptr, std::size_t size, std::size_t nmemb, void* userdata) -> std::size_t {
        const std::size_t total = size * nmemb;
        auto* c = static_cast<CurlCtx*>(userdata);
        if (c->on_chunk) {
            if (c->resp->bytes_received >= c->max_bytes) return total;
            const std::size_t take = std::min(total, c->max_bytes - c->resp->bytes_received);
            if (!(*c->on_chunk)(ptr, take)) {
                c->aborted = true;
                return 0;
            }
            c->resp->bytes_received += take;
            return total;
        }
        if (c->resp->body.size() < c->max_bytes) {
            const std::size_t take = std::min(total, c->max_bytes - c->resp->body.size());
            c->resp->body.append(ptr, take);
            c->resp->bytes_received = c->resp->body.size();
        }
        return total;
    };

    auto header_cb = +[](char* ptr, std::size_t size, std::size_t nmemb, void* userdata) -> std::size_t {
        const std::size_t total = size * nmemb;
        auto* c = static_cast<CurlCtx*>(userdata);
        c->resp->raw_headers.append(ptr, total);
        std::string h(ptr, total);
        if (starts_with_ci(h, "Content-Type:")) {
            c->resp->content_type = trim_sv(h.substr(13));
        } else if (starts_with_ci(h, "Set-Cookie:")) {
            c->resp->set_cookies.push_back(trim_sv(h.substr(11)));
        }
        return total;
    };

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
    curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); // auto gzip/deflate/br
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(opts.timeout_ms));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "IGRIS/0.2.0 (+https://github.com/KnightShadows/Igris)");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);

    const std::string method = opts.method.empty() ? "GET" : opts.method;
    if (method == "HEAD") {
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    } else if (method != "GET") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
    }
    if (!opts.post_body.empty()) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, opts.post_body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(opts.post_body.size()));
    }

    struct curl_slist* hdr_list = nullptr;
    if (!opts.content_type.empty()) {
        hdr_list = curl_slist_append(hdr_list, ("Content-Type: " + opts.content_type).c_str());
    }
    if (!opts.cookie_header.empty()) {
        hdr_list = curl_slist_append(hdr_list, ("Cookie: " + opts.cookie_header).c_str());
    }
    for (const auto& h : opts.extra_headers) {
        if (!h.empty()) hdr_list = curl_slist_append(hdr_list, h.c_str());
    }
    if (hdr_list) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdr_list);

    const CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        resp.error = curl_easy_strerror(rc);
    } else {
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        resp.status_code = static_cast<int>(code);
        char* eff_url = nullptr;
        if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &eff_url) == CURLE_OK && eff_url) {
            resp.final_url = eff_url;
        }
    }

    if (hdr_list) curl_slist_free_all(hdr_list);
    resp.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return resp;
#else
    HINTERNET session = get_shared_session();
    if (!session) { resp.error = "Failed to initialize WinHTTP session."; return resp; }

    const std::wstring wurl = utf8_to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[4096]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        resp.error = "Invalid URL: " + url;
        return resp;
    }

    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path_and_query(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0) {
        path_and_query.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    if (path_and_query.empty()) path_and_query = L"/";

    HINTERNET conn = WinHttpConnect(session, host.c_str(), uc.nPort, 0);
    if (!conn) { resp.error = "Connection failed (error " + std::to_string(GetLastError()) + ")"; return resp; }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const std::wstring wmethod = utf8_to_wide(opts.method.empty() ? "GET" : opts.method);
    HINTERNET req = WinHttpOpenRequest(conn, wmethod.c_str(), path_and_query.c_str(),
                                       nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        resp.error = "Failed to open request (error " + std::to_string(GetLastError()) + ")";
        WinHttpCloseHandle(conn);
        return resp;
    }

    WinHttpSetTimeouts(req, opts.timeout_ms, opts.timeout_ms, opts.timeout_ms, opts.timeout_ms);
    bool has_accept = false;
    for (const auto& h : opts.extra_headers) {
        if (starts_with_ci(h, "Accept:")) {
            has_accept = true;
            break;
        }
    }
    std::wstring hdrs;
    if (!has_accept) {
        hdrs += L"Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n";
    }
    hdrs += L"Accept-Language: en-US,en;q=0.9\r\n";
    if (!opts.cookie_header.empty()) {
        hdrs += L"Cookie: " + utf8_to_wide(opts.cookie_header) + L"\r\n";
    }
    if (!opts.content_type.empty()) {
        hdrs += L"Content-Type: " + utf8_to_wide(opts.content_type) + L"\r\n";
    }
    for (const auto& h : opts.extra_headers) {
        if (!h.empty()) {
            hdrs += utf8_to_wide(h) + L"\r\n";
        }
    }

    LPVOID body_ptr = opts.post_body.empty() ? WINHTTP_NO_REQUEST_DATA
                                             : const_cast<char*>(opts.post_body.data());
    const DWORD body_len = static_cast<DWORD>(opts.post_body.size());

    BOOL ok = WinHttpSendRequest(req, hdrs.c_str(), static_cast<DWORD>(hdrs.size()),
                                 body_ptr, body_len, body_len, 0);
    if (ok) ok = WinHttpReceiveResponse(req, nullptr);
    if (!ok) {
        const DWORD err = GetLastError();
        switch (err) {
            case 12002: resp.error = "Request timed out (12002)"; break;
            case 12007: resp.error = "DNS lookup failed — check domain or internet connection (12007)"; break;
            case 12029: resp.error = "Connection refused or server unreachable (12029)"; break;
            case 12030: resp.error = "Connection reset by server (12030)"; break;
            case 12175: resp.error = "TLS/SSL security handshake failed (12175)"; break;
            default:    resp.error = "Network error " + std::to_string(err); break;
        }
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(conn);
        return resp;
    }

    DWORD status = 0, status_sz = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
    resp.status_code = static_cast<int>(status);

    // Raw response headers (for CLI -i / -I)
    DWORD rh_sz = 0;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                        nullptr, &rh_sz, WINHTTP_NO_HEADER_INDEX);
    if (rh_sz > 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::wstring wrh(rh_sz / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                                wrh.data(), &rh_sz, WINHTTP_NO_HEADER_INDEX)) {
            if (!wrh.empty() && wrh.back() == L'\0') wrh.pop_back();
            resp.raw_headers = wide_to_utf8(wrh);
        }
    }

    // Content-Type
    DWORD ct_sz = 0;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                        nullptr, &ct_sz, WINHTTP_NO_HEADER_INDEX);
    if (ct_sz > 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::wstring wct(ct_sz / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                wct.data(), &ct_sz, WINHTTP_NO_HEADER_INDEX)) {
            if (!wct.empty() && wct.back() == L'\0') wct.pop_back();
            resp.content_type = wide_to_utf8(wct);
        }
    }

    // Collect Set-Cookie headers
    DWORD sc_index = 0;
    while (sc_index < 32) {
        DWORD sc_sz = 0;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX,
                            nullptr, &sc_sz, &sc_index);
        if (sc_sz == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        std::wstring wsc(sc_sz / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX,
                                wsc.data(), &sc_sz, &sc_index)) {
            if (!wsc.empty() && wsc.back() == L'\0') wsc.pop_back();
            resp.set_cookies.push_back(wide_to_utf8(wsc));
        } else {
            break;
        }
    }

    // Final URL after redirects
    DWORD url_sz = 0;
    WinHttpQueryOption(req, WINHTTP_OPTION_URL, nullptr, &url_sz);
    if (url_sz > 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        std::wstring wfinal(url_sz / sizeof(wchar_t), L'\0');
        if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, wfinal.data(), &url_sz)) {
            if (!wfinal.empty() && wfinal.back() == L'\0') wfinal.pop_back();
            resp.final_url = wide_to_utf8(wfinal);
        }
    }

    const std::size_t max_body = opts.max_body_bytes > 0 ? opts.max_body_bytes : (4 * 1024 * 1024);
    if (!opts.on_chunk) {
        resp.body.reserve(std::min<std::size_t>(max_body, 64 * 1024));
    }
    std::vector<char> chunk(64 * 1024);
    while (resp.bytes_received < max_body) {
        DWORD downloaded = 0;
        if (!WinHttpReadData(req, chunk.data(), static_cast<DWORD>(chunk.size()), &downloaded) || downloaded == 0) {
            break;
        }
        const std::size_t take = std::min<std::size_t>(downloaded, max_body - resp.bytes_received);
        if (opts.on_chunk) {
            if (!opts.on_chunk(chunk.data(), take)) {
                resp.error = "Download aborted by output handler";
                break;
            }
        } else {
            resp.body.append(chunk.data(), take);
        }
        resp.bytes_received += take;
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    resp.elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return resp;
#endif
}

HttpResponse http_get(const std::string& url, int timeout_ms) {
    HttpRequestOptions opts;
    opts.timeout_ms = timeout_ms;
    opts.method = "GET";
    return http_request(url, opts);
}

HttpResponse http_post(const std::string& url,
                       const std::string& body,
                       const std::string& content_type,
                       int timeout_ms) {
    HttpRequestOptions opts;
    opts.timeout_ms = timeout_ms;
    opts.method = "POST";
    opts.content_type = content_type;
    opts.post_body = body;
    return http_request(url, opts);
}

} // namespace scout
