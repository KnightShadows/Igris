# IGRIS Architecture

**IGRIS v0.2.0** is a modular, CLI-only package, dependency, and system manager written in **C++20 (Beru + CMake)** with a **pure-`std` Rust memory-safety core (`igris-safe`)**.

## High-Level Layout

```text
igris (C++20 CLI)
├── src/main.cpp              # Command router, igris fetch, igris hash, igris git, igris db
├── src/net.{hpp,cpp}         # Persistent HTTP/2 engine (WinHTTP on Windows, libcurl on POSIX)
└── src/pm/
    ├── process.{hpp,cpp}     # Safe process runner (CreateProcessA on Windows, fork/execvp on POSIX)
    ├── db.{hpp,cpp}          # SQLite3 WAL database (packages, deps, refs, history, profiles)
    ├── winget.{hpp,cpp}      # WinGet provider (--source winget speedup + table parser)
    ├── sources.{hpp,cpp}     # Multi-source discovery (WinGet/Scoop/Choco/Brew/apt/GitHub)
    ├── deps.{hpp,cpp}        # System runtime detection & ownership-safe cleanup
    ├── installer.{hpp,cpp}   # Universal installer (EXE/MSI/ZIP/PS1 with Zip-Slip & SHA-256)
    ├── env.{hpp,cpp}         # PATH inspection, add-path, and backup-first clean
    ├── profiles.{hpp,cpp}    # Reproducible JSON profiles (~/.igris/profiles/)
    ├── sys.{hpp,cpp}         # System utilities (info, disk, ports, ps, kill, services, ip, clean)
    ├── safe_bridge.{hpp,cpp} # Dynamic loader (LoadLibraryA / dlopen) for igris-safe
    └── cli.{hpp,cpp}         # Parallel multi-source search, install, uninstall, doctor, deps

igris-safe (Rust cdylib, #![forbid(unsafe_code)] core)
├── src/guards.rs             # URL validator, installer detector, Zip-Slip guard, filename sanitizer, SHA-256
└── src/lib.rs                # C ABI exports (compatible across MSVC Rust & MinGW C++)
```

## Key Design Decisions

- **No shell concatenation:** External processes run via `CreateProcessA` (Windows) or `fork`/`execvp` (Linux/macOS) with explicit argv arrays.
- **Rust for untrusted inputs:** URLs, archive entry paths, filenames, installer formats, and SHA-256 hashing execute inside `igris_safe` with zero external crates.
- **Ownership-safe dependency tracking:** Pre-existing and external runtimes (`vcruntime`, `dotnet`, `python`, `node`, `java`, `git`, `ffmpeg`) are never auto-removed even when `ref_count == 0`.
- **SQLite3 WAL persistence:** Independent database (`~/.igris/igris_pm.db`) with foreign keys, schema versioning, integrity checks, and `igris db backup`/`restore`.
- **Parallel package search:** `igris search` queries WinGet, Scoop, Chocolatey, and GitHub (`--online`) concurrently via `std::async`.
- **Persistent HTTP/2 engine:** `igris fetch` reuses keep-alive sessions with custom `IGRIS/0.2.0` User-Agent and supports resumable downloads (`-C/--continue`).
