# IGRIS

**Intelligent Windows Package & Dependency Management System**

> *One system. Every dependency. Complete control.*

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

## Quick Start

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

# Universal installer (SHA-256 & Zip-Slip verified by Rust core)
igris install-file https://example.com/tool.zip --sha256 <hex>
igris install-file setup.msi
igris install-file script.ps1 --allow-script

# Environment & PATH management
igris env doctor
igris env path
igris env get PATH
igris env add-path C:\MyTools\bin --dry-run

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
```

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

Prerequisites: **Beru**, **CMake 3.20+**, **C++20 compiler** (MinGW UCRT64 / GCC / Clang), **SQLite3**, **Rust (Cargo)** for `igris-safe`.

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

Copy `build\igris.exe` and `igris-safe\target\release\igris_safe.dll` to a folder on your `PATH` (e.g. `%USERPROFILE%\.igris\bin\`).

---

## Platform Support Status

| Feature | Windows | Linux | macOS |
|---|---|---|---|
| C++ build + unit tests (CI) | ✅ | ✅ | ✅ |
| `igris-safe` Rust core | ✅ | ✅ (CI) | ✅ (CI) |
| `igris sources` detection | WinGet / Scoop / Choco / GitHub | apt / dnf / pacman / flatpak / GitHub | Homebrew / GitHub |
| WinHTTP HTTP/2 (`igris fetch`) | ✅ | Planned (`libcurl`) | Planned (`libcurl`) |
| Safe process runner (`CreateProcessA`) | ✅ | Planned (`fork`/`execvp`) | Planned (`fork`/`execvp`) |
| Persistent PATH editing | ✅ (`HKCU\Environment`) | Inspection only | Inspection only |

---

## License

See [LICENSE](LICENSE).
