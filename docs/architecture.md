# Igris Browser Architecture

## Pipeline

Every web page flows through strict, testable, UI-independent stages:

```text
URL
 -> HTTP Request (networking: WinHTTP / libcurl)
 -> HTTP Response (TLS, redirects, cookies, decompression, ad-block shield)
 -> HTML Parser -> DOM Tree (src/dom.hpp, src/dom.cpp)
 -> CSS Parser -> Stylesheet & Cascade (src/css.hpp, src/css.cpp)
 -> Layout Engine -> LayoutBox Tree with (x, y, w, h) & hit_test (src/layout.hpp, src/layout.cpp)
 -> Display List -> TextRun, Rule, Link, Image (src/display_list.hpp, src/display_list.cpp)
 -> Terminal Renderer (src/tui.cpp, zero-alloc frame diffing, DEC Synchronized Output)
```

## Module Boundaries

- **Engine Core (`igris::engine`)**: `dom`, `css`, `layout`, `display_list` — zero dependency on the TUI framework.
- **Browser Core (`scout::BrowserEngine`)**: headless navigation, cookies, history, bookmarks, downloads, page/search cache, ad-block shield, and MCP JSON-RPC interface.
- **Networking**: native WinHTTP (Windows) with planned `curl` (`8.21.0`) cross-platform backend via Beru.
- **Media**: native GDI+ 24-bit RGB half-block image renderer + `yt-dlp`/`ffmpeg` in-terminal video playback (`Ctrl+P`).
- **TUI & CLI**: chrome-style multi-tab terminal interface + CLI (`tui`, `web`, `index`, `search`, `bench`, `mcp`).

## Beru Dependency Audit (v0.6.9, 223 packages indexed)

| Component | Package | Status in Beru Registry |
|---|---|---|
| TUI | `ftxui` | Available (`5.0.0`) |
| HTTP | `curl` | Available (`8.21.0`) |
| Storage | `sqlite3` | In registry (`3.46.0`), **SHA-256 mismatch** in index (`expected: 678e72...`, `actual: 6f8e6a...`); linked via CMake fallback until hash is fixed |
| Logging | `spdlog` | Available (`1.14.1`) — **added & built via Beru** |
| Testing | `catch2` | Available (`3.7.0`) |
| HTML/CSS | `lexbor` | Custom recipe validated: `recipes/lexbor/recipe.toml` (`v2.4.0`) |
| JavaScript | `quickjs` | Custom recipe validated: `recipes/quickjs/recipe.toml` (`v2024.1.13`) |
| URL | `ada` | Custom recipe validated: `recipes/ada/recipe.toml` (`v2.9.2`) |
| SQLite (fixed hash) | `sqlite3` | Custom recipe validated: `recipes/sqlite3/recipe.toml` (`v3.46.0`) |
