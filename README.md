<div align="center">
<pre>
 ██╗ ██████╗ ██████╗ ██╗███████╗
 ██║██╔════╝ ██╔══██╗██║██╔════╝
 ██║██║  ███╗██████╔╝██║███████╗
 ██║██║   ██║██╔══██╗██║╚════██║
 ██║╚██████╔╝██║  ██║██║███████║
 ╚═╝ ╚═════╝ ╚═╝  ╚═╝╚═╝╚══════╝
</pre>
</div>

<p align="center"><strong>Intelligent Windows Package, Media &amp; System Management CLI</strong></p>

<p align="center">
  <a href="https://github.com/KnightShadows/Igris/actions/workflows/release.yml"><img src="https://github.com/KnightShadows/Igris/actions/workflows/release.yml/badge.svg" alt="Release CI" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="License: MIT" /></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C.svg" alt="C++20" />
  <img src="https://img.shields.io/badge/Rust-igris--safe-orange.svg" alt="Rust igris-safe" />
  <img src="https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-lightgrey.svg" alt="Platforms: Windows | Linux | macOS" />
</p>

<p align="center"><em>One system. Every dependency. Complete control.</em></p>

IGRIS is a fast, CLI-only software and dependency manager written in **C++20 (Beru + CMake)** with a **pure-`std` Rust memory-safety core (`igris-safe`)** and an independent **SQLite WAL** database.

It uses **WinGet** as its primary package source on Windows, automatically detects **Scoop** and **Chocolatey** (plus **Homebrew** on macOS and **apt/dnf/pacman/flatpak** on Linux), and falls back to **GitHub** online search via native HTTP/2.

---

## Features

- **Unified Package Management:** Search, install, uninstall, upgrade, list, inspect, and track packages with an independent SQLite database (`%USERPROFILE%\.igris\igris_pm.db`).
- **Smart Multi-Source Discovery:** Auto-detects installed package managers (`igris sources`) and searches/falls back across WinGet → Scoop → Chocolatey → GitHub Releases.
- **Intelligent Dependency & Runtime Engine:** Detects pre-existing system runtimes (`vcruntime`, `dotnet`, `python`, `node`, `java`, `git`, `ffmpeg`), tracks shared references, and **never auto-removes** `pre-existing` or `external` runtimes.
- **Universal Installer (`igris install-file`):** Handles `.msi`, `.exe`, `.zip`, and `.ps1` (requires explicit `--allow-script`).
- **Rust Memory-Safety Core (`igris-safe`):** `#![forbid(unsafe_code)]` pure-`std` Rust library providing URL validation, installer detection, **Zip-Slip path-traversal protection**, filename sanitization, and streaming **FIPS 180-4 SHA-256** verification.
- **Environment & PATH Manager:** Audits User/System PATH for broken and duplicate entries and safely appends directories (`--dry-run` supported).
- **Reproducible Profiles:** Create, share, export, import, and install JSON package profiles.
- **Fast HTTP/HTTPS CLI (`igris fetch`):** Binary-safe downloads (up to 256 MB), custom headers, `POST`/`@file`, `-I`, `-f`, and native HTTP/2 + TLS + gzip/deflate — designed to replace `Invoke-WebRequest` / `Invoke-RestMethod`.

---

## Install

### One-Line Install (adds `igris` to `PATH` automatically)

**Windows (PowerShell):**
```powershell
irm https://raw.githubusercontent.com/KnightShadows/Igris/main/install.ps1 | iex
```

**Linux / macOS:**
```bash
curl -fsSL https://raw.githubusercontent.com/KnightShadows/Igris/main/install.sh | sh
```

After installation, run `igris doctor` or `igris --help` immediately.

### Manual Download (Windows x64)

Download `igris-windows-x64.zip` from [GitHub Releases](https://github.com/KnightShadows/Igris/releases), extract both `igris.exe` and `igris_safe.dll` into `%USERPROFILE%\.igris\bin\`, and add that folder to your User `PATH`.

Or with PowerShell:
```powershell
Invoke-WebRequest -Uri "https://github.com/KnightShadows/Igris/releases/latest/download/igris-windows-x64.zip" -OutFile igris.zip
Expand-Archive igris.zip -DestinationPath "$env:USERPROFILE\.igris\bin" -Force
Remove-Item igris.zip
```

### Linux (x64)

Download `igris-linux-x64.tar.gz` from [GitHub Releases](https://github.com/KnightShadows/Igris/releases):
```bash
curl -fsSL https://github.com/KnightShadows/Igris/releases/latest/download/igris-linux-x64.tar.gz -o igris.tar.gz
mkdir -p "$HOME/.igris/bin"
tar -xzf igris.tar.gz -C "$HOME/.igris/bin"
rm igris.tar.gz
export PATH="$HOME/.igris/bin:$PATH"
```

### macOS (Apple Silicon / arm64)

Download `igris-macos-arm64.tar.gz` from [GitHub Releases](https://github.com/KnightShadows/Igris/releases):
```bash
curl -fsSL https://github.com/KnightShadows/Igris/releases/latest/download/igris-macos-arm64.tar.gz -o igris.tar.gz
mkdir -p "$HOME/.igris/bin"
tar -xzf igris.tar.gz -C "$HOME/.igris/bin"
rm igris.tar.gz
export PATH="$HOME/.igris/bin:$PATH"
```

> Keep `igris` and its companion Rust safety library (`igris_safe.dll` / `libigris_safe.so` / `libigris_safe.dylib`) in the same folder.

---

## Quick Start

See the full CLI reference in [docs/commands.md](docs/commands.md) (including `igris sys` for system info, disk, ports, processes, services, IP, and temp cleanup).

```powershell
# System health, WinGet, Rust safety core, DB & runtime scan
igris doctor

# Detect available package managers & sources
igris sources

# Search across WinGet, Scoop, Chocolatey & GitHub (--online)
igris search ripgrep --online

# Install, upgrade, list, inspect
igris install vscode
igris install Microsoft.VisualStudioCode --version 1.95.0
igris upgrade --all
igris list --igris-only
igris info git
igris outdated

# Shared dependency & runtime inspection
igris deps check
igris deps tree vscode
igris deps why vcruntime
igris deps reverse vcruntime
igris deps cleanup

# Universal installer (also works via `igris install <url|file>`)
igris install https://example.com/tool.zip --sha256 <hex>
igris install-file setup.msi
igris install-file script.ps1 --allow-script

# Run Git commands through IGRIS
igris git status
igris git clone https://github.com/KnightShadows/Igris.git

# Smart ecosystem runners (auto-picks fastest installed tool: bun / uv / beru / cargo)
igris js install
igris py install requests
igris cpp build
igris rs test

# Environment & PATH management
igris env doctor
igris env clean --dry-run
igris env path
igris env get PATH
igris env add-path C:\MyTools\bin --dry-run

# Database backup & restore
igris db backup
igris db restore path\to\igris_pm.backup.db

# Reproducible profiles
igris profile create developer "Dev environment"
igris profile add developer Microsoft.VisualStudioCode
igris profile add developer Git.Git
igris profile export developer developer.json
igris profile import developer.json
igris profile install developer

# Fast HTTP/HTTPS CLI (replaces Invoke-WebRequest / Invoke-RestMethod)
igris fetch https://example.com -o page.html
igris fetch -s https://api.github.com/zen
igris fetch -X POST -d '{"key":"value"}' https://httpbin.org/post
igris fetch -I https://example.com
igris fetch -f https://example.com/404

# Memory-safe SHA-256 file hash
igris hash path\to\file.exe

# Search & download images, PDFs, and videos
igris image search red panda --limit 5
igris image download "red panda" --limit 5 --out images
igris pdf search "neural networks" --limit 3
igris pdf download "neural networks" --limit 3 --out pdfs
igris pdf download https://example.com/book.pdf --out pdfs
igris video download https://example.com/clip.mp4 --out videos
igris video download "https://youtube.com/watch?v=..." --out videos
igris video download "https://youtube.com/watch?v=..." --audio --out music

# Built-in MCP server for AI agents (Claude Code, Antigravity, Cursor, etc.)
igris mcp
```

---

## Complete Command Reference

| Command | Description |
|---|---|
| `igris search <query> [--json] [--online]` | Search WinGet, Scoop, Chocolatey & GitHub |
| `igris sources` | Show detected package managers & sources |
| `igris install <pkg\|id\|url\|file> [opts]` | Install & track package, URL, or local installer |
| `igris install-file <path\|url> [opts]` | Install `.exe`/`.msi`/`.zip`/`.ps1` with SHA-256 & Zip-Slip guard |
| `igris uninstall <pkg\|id>` | Uninstall package (preserves shared runtimes) |
| `igris upgrade <pkg\|id> \| --all` | Upgrade one or all packages |
| `igris list [--igris-only] [--json]` | List installed packages |
| `igris info <pkg\|id>` | Show package metadata |
| `igris outdated [--json]` | List available upgrades |
| `igris sync` | Sync SQLite DB with installed WinGet packages |
| `igris deps <check\|tree\|why\|reverse\|cleanup>` | Inspect shared runtimes & reference counts |
| `igris env <path\|doctor\|clean\|get\|add-path>` | Inspect & safely manage Windows `PATH`/env |
| `igris sys <info\|disk\|ports\|ps\|kill\|services\|startup\|fw\|ip\|clean>` | Fast Windows system utilities |
| `igris db <backup [file]\|restore <file>>` | Atomic WAL-safe DB backup & restore |
| `igris profile <list\|create\|add\|remove\|show\|install\|export\|import\|delete>` | Manage reproducible JSON profiles |
| `igris history [--json]` | Show installation & operation history |
| `igris doctor` | System, WinGet, Rust core, DB & runtime healthcheck |
| `igris hash <file>` | Streaming SHA-256 via `igris-safe` |
| `igris fetch <url> [opts] \| --urls file.txt` | Fast streaming HTTP/HTTPS client (HTTP/2 + resume) |
| `igris web <query>` | DuckDuckGo Instant Answer lookup |
| `igris image <search\|download> <query> [--limit N] [--out dir] [--json]` | Search & download images (Wikimedia Commons + Openverse) |
| `igris pdf <search\|download> <query\|url> [--limit N] [--out dir] [--json]` | Search & download PDFs (Wikimedia Commons + arXiv) |
| `igris video <search\|download> <query\|url> [--limit N] [--out dir] [--audio]` | Download videos (direct streaming or `yt-dlp`) |
| `igris git <args...>` | Run Git commands through IGRIS |
| `igris js\|npm\|py\|pip\|uv\|cpp\|beru\|rs\|cargo <args...>` | Fastest ecosystem runner (`bun`/`uv`/`beru`/`cargo`) |
| `igris new <cpp\|rs\|py\|js> <name>` | Scaffold a new project |
| `igris completions <pwsh\|bash\|zsh\|fish>` | Print shell tab-completion script |
| `igris mcp` | Run as stdio JSON-RPC 2.0 MCP server for AI agents |
| `igris self-update` | Download & apply the latest IGRIS release |

---

## Project Layout

```text
├── Beru.toml / Beru.lock          # C++20 Beru manifest
├── CMakeLists.txt / CMakePresets.json
├── .github/workflows/release.yml  # Cross-platform CI (Windows/Linux/macOS)
├── igris-safe/                    # Pure-std Rust memory-safety core (cdylib)
│   └── src/
│       ├── guards.rs              # URL, Zip-Slip, filename, installer, SHA-256
│       └── lib.rs                 # C ABI exports
├── src/
│   ├── main.cpp                   # CLI router + igris fetch + igris hash
│   ├── net.{hpp,cpp}              # Native WinHTTP HTTP/2 + TLS client
│   └── pm/
│       ├── process.{hpp,cpp}      # Safe CreateProcessA runner + privilege check
│       ├── db.{hpp,cpp}           # SQLite3 WAL package & dependency database
│       ├── winget.{hpp,cpp}       # WinGet provider & table parser
│       ├── sources.{hpp,cpp}      # Scoop / Choco / Brew / apt / GitHub discovery
│       ├── deps.{hpp,cpp}         # Runtime detector & safe ownership engine
│       ├── installer.{hpp,cpp}    # EXE / MSI / ZIP / PS1 installer engine
│       ├── env.{hpp,cpp}          # PATH & environment inspector / updater
│       ├── profiles.{hpp,cpp}     # JSON software profiles
│       ├── safe_bridge.{hpp,cpp}  # Dynamic loader for igris_safe.dll
│       └── cli.{hpp,cpp}          # CLI command handlers
├── tests/test_main.cpp            # C++ unit tests
├── recipes/sqlite3/recipe.toml    # Beru SQLite3 recipe
└── docs/                          # Architecture & Beru guides
```

---

## Build From Source

### Windows (MSYS2 UCRT64 + Beru + Rust)

```powershell
# 1. Build & test Rust memory-safety core
cd igris-safe
cargo test
cargo build --release
cd ..

# 2. Audit, build & test C++20 CLI
beru audit
beru build -j 2
cmake --build build --target igris_tests -j 2
beru test
```

### Linux (Ubuntu / Debian)

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake libspdlog-dev libsqlite3-dev libcurl4-openssl-dev

cd igris-safe && cargo test && cargo build --release && cd ..
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### macOS (Homebrew)

```bash
brew install cmake spdlog sqlite

cd igris-safe && cargo test && cargo build --release && cd ..
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Copy the built `igris` binary and `igris_safe` shared library (`igris_safe.dll`, `libigris_safe.so`, or `libigris_safe.dylib`) into a folder on your `PATH` (e.g. `~/.igris/bin/`).

---

## Platform Support Status

| Feature | Windows | Linux | macOS |
|---|---|---|---|
| C++ build + unit tests (CI) | ✅ | ✅ | ✅ |
| `igris-safe` Rust core | ✅ | ✅ (`dlopen`) | ✅ (`dlopen`) |
| `igris sources` detection | WinGet / Scoop / Choco / GitHub | apt / dnf / pacman / flatpak / GitHub | Homebrew / GitHub |
| HTTP/2 engine (`igris fetch`) | ✅ (WinHTTP) | ✅ (`libcurl`) | ✅ (`libcurl`) |
| Safe process runner | ✅ (`CreateProcessA`) | ✅ (`fork`/`execvp`) | ✅ (`fork`/`execvp`) |
| Persistent PATH editing & cleanup | ✅ (`HKCU\Environment`) | Inspection only | Inspection only |

---

## License

See [LICENSE](LICENSE).
