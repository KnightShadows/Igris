#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace scout {

struct HttpResponse {
    int status_code = 0;
    std::string final_url;
    std::string content_type;
    std::string raw_headers;
    std::string body;
    std::vector<std::string> set_cookies;
    std::size_t bytes_received = 0;
    double elapsed_ms = 0.0;
    std::string error;
    bool blocked = false;

    bool ok() const { return !blocked && error.empty() && status_code >= 200 && status_code < 400; }
};

struct HttpRequestOptions {
    int timeout_ms = 10000;
    std::string cookie_header;
    std::string content_type;
    std::string method = "GET";
    std::string post_body;
    std::vector<std::string> extra_headers;
    std::size_t max_body_bytes = 4 * 1024 * 1024;
    bool apply_adblock = true;
    // Optional streaming callback. When set, body chunks are delivered here instead of
    // being buffered in HttpResponse::body. Return false to abort the transfer.
    std::function<bool(const char*, std::size_t)> on_chunk;
};

// Returns true if input looks like a URL or domain name (e.g. "https://...", "example.com", "localhost:8080").
bool looks_like_url(std::string_view input);

// Normalize user input into a full URL (prepending https:// if missing scheme).
std::string normalize_url(std::string_view input);

// Extract lowercase hostname from a URL.
std::string extract_host(std::string_view url);

// Resolve a possibly-relative href against a base URL.
std::string resolve_url(std::string_view base_url, std::string_view href);

// Returns true if URL host matches the built-in ad/tracker blocklist.
bool is_blocked_url(std::string_view url);

// Perform an HTTP/HTTPS request using native WinHTTP (TLS + keep-alive + decompression + cookies).
HttpResponse http_request(const std::string& url, const HttpRequestOptions& opts = {});

// Convenience wrappers.
HttpResponse http_get(const std::string& url, int timeout_ms = 10000);
HttpResponse http_post(const std::string& url,
                       const std::string& body,
                       const std::string& content_type = "application/x-www-form-urlencoded",
                       int timeout_ms = 10000);

} // namespace scout
