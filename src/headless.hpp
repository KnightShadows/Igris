#pragma once

#include <string>
#include <string_view>

namespace scout {

struct HeadlessResult {
    bool ok = false;
    std::string html;
    std::string engine_path;
    std::string error;
    double elapsed_ms = 0.0;
};

// Locate an installed Chromium-based browser (Edge / Chrome / Chromium).
std::string find_headless_browser();

// Heuristic: true when raw HTML looks like a client-side JavaScript SPA shell
// (empty/tiny body, React/Next/Vue root, or "enable JavaScript" message).
bool looks_like_js_spa(std::string_view html, std::size_t visible_lines);

// Fetch a URL via headless Chromium/Edge (--headless=new --dump-dom) so real
// JavaScript executes silently in the background with zero GUI window.
HeadlessResult fetch_with_headless(const std::string& url, int timeout_ms = 18000);

} // namespace scout
