# Igris Browser

A fast, zero-dependency C++20 terminal web browser and search engine built with **Beru**.

## Features
- **Chrome-style multi-tab TUI** with obsidian & blood-red 24-bit RGB theme
- **Live web browsing** via native WinHTTP (TLS/HTTPS, keep-alive connection pooling, gzip/deflate decompression, automatic redirects)
- **DuckDuckGo web search** (`html.duckduckgo.com` with automatic Instant Answer JSON API fallback)
- **Local BM25 search engine** (`~1.35 us` avg query latency in Release mode) with phrase search (`"exact"`), prefix expansion (`pref*`), and negation (`-word`)
- **In-memory page & search caches** for instant `0 ms` Back/Forward navigation (`CACHE` badge)
- **Bookmarks** persisted to `.igris_bookmarks.txt`, plus session **History**
- **In-page Find** (`Ctrl+F` or `/`), **Mouse wheel & click support**, **Save Page** (`Ctrl+S`), and **Copy URL** (`Ctrl+Y`)
- **Single-pass HTML-to-terminal renderer** with numbered clickable links

## Quick Install (One Command)

**Windows (PowerShell):**
```powershell
irm https://raw.githubusercontent.com/KnightShadows/Igris-Browser/main/install.ps1 | iex
```

**Linux / macOS:**
```sh
curl -fsSL https://raw.githubusercontent.com/KnightShadows/Igris-Browser/main/install.sh | sh
```

After installing, run `igris` in your terminal to launch.

## Multimedia & Graphics Protocols
- **Auto-detected terminal graphics**:
  - **Sixel** (Windows Terminal, `foot`, `mlterm`)
  - **Kitty Graphics Protocol** (Kitty, WezTerm, Ghostty)
  - **24-bit RGB Unicode Half-Blocks (`▀`)** universal fallback
- **HTML5 `<video>`, `<audio>`, and `<source>`** tags render as playable links (`Ctrl+P` plays inside the terminal; `Space` pauses/resumes; `m` cycles `halfblock`/`sixel`/`kitty`; `q`/`Esc` stops).
- **CLI Commands**:
  - `igris` — launch the TUI browser
  - `igris play <url|file> [--graphics auto|sixel|kitty|halfblock]` — play video directly in the terminal
  - `igris caps` — print detected terminal graphics protocol
  - `igris web <query>` — search DuckDuckGo from CLI
  - `igris mcp` — start the MCP JSON-RPC 2.0 stdio server

## Build & Run (with Beru)
```powershell
# Memory safety audit
beru audit

# Debug build & unit tests
beru build
cmake --build build --target scout_tests
beru test

# Optimized Release build (-O3 -march=native)
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release

# Launch Igris Browser
.\build-release\igris.exe
```

## Keyboard Shortcuts
| Key | Action |
|---|---|
| `Ctrl+L` | Focus omnibox (URL, search query, or `igris://` page) |
| `Enter` | Search DuckDuckGo / open URL / follow selected link |
| `Tab` | Switch `DDG`/`LOCAL` (Home/Search) or jump to next link (Web) |
| `1` – `9` | Quick-follow numbered link on a web page |
| `Ctrl+F` or `/` | Find text inside the current page (`Enter` = next match) |
| `Ctrl+D` | Bookmark / unbookmark current web page |
| `Ctrl+B` | Open Bookmarks (`d`/`Delete` removes selected) |
| `Ctrl+H` | Open Browsing History |
| `Ctrl+S` | Save current web page to `downloads/*.txt` |
| `Ctrl+Y` | Copy current URL to clipboard |
| `Ctrl+T` / `Ctrl+W` | New tab / Close tab |
| `Ctrl+Tab` | Switch to next tab |
| `Alt+Left` / `Alt+Right` | Back / Forward (instant from cache) |
| `Ctrl+R` | Reload fresh (bypass cache) |
| `Ctrl+U` | Clear omnibox and return Home |
| `Esc` / `Ctrl+Q` | Back / Quit |

## Internal Pages
- `igris://home` — New Tab page
- `igris://bookmarks` — Saved bookmarks
- `igris://history` — Session browsing history
- `igris://help` — Keyboard shortcuts guide
