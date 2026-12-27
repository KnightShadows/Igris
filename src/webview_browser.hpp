#pragma once

#include <string>

namespace igris::gui {

// Launch the real Chromium-powered Igris Browser window (Microsoft Edge WebView2 on Windows).
// Supports YouTube, video + audio, full JavaScript, CSS, logins, cookies, and fullscreen media.
// Returns process exit code.
int run_webview_browser(const std::string& initial_url = "https://duckduckgo.com");

} // namespace igris::gui
