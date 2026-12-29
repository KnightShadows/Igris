# CLAUDE.md

IGRIS is a fast, native C++20 Windows package, dependency, HTTP, Git, and system management CLI with a pure-`std` Rust memory-safety core (`igris-safe`) and SQLite WAL state (`%USERPROFILE%\.igris\igris_pm.db`).

## Build, Audit & Test
Always use `beru` for C++ workflows (do not invoke raw `cmake`/`ninja` directly):

```powershell
beru audit       # Static memory-safety audit
beru build -j 2  # Build libigris_core.a and igris.exe
beru test        # Rebuild test targets and run ctest
```

For the Rust safety core (`igris-safe/`):

```powershell
cargo check --manifest-path igris-safe/Cargo.toml
cargo test --manifest-path igris-safe/Cargo.toml
cargo build --release --manifest-path igris-safe/Cargo.toml
```

## Architecture
- `igris-safe/src/guards.rs` — `#![forbid(unsafe_code)]` URL validation, installer detection, Zip-Slip guard, filename sanitization, and streaming SHA-256.
- `igris-safe/src/lib.rs` — C ABI exports loaded dynamically by `src/pm/safe_bridge.cpp`.
- `src/net.{hpp,cpp}` — Native WinHTTP (Windows) / libcurl (POSIX) HTTP/2 client with `on_chunk` direct-to-disk streaming.
- `src/pm/mcp.{hpp,cpp}` — Built-in stdio JSON-RPC 2.0 MCP server (`igris mcp`).
- `src/pm/process.{hpp,cpp}` — Safe `CreateProcessA` / `fork`+`execvp` runner with `quote_win_arg()` and `escape_cmd_arg()`.
- `src/pm/installer.cpp` — EXE/MSI/ZIP/PS1 installer with `ps_quote()` and fail-closed Zip-Slip validation.
- `src/pm/db.{hpp,cpp}` — SQLite3 WAL package/dependency/history DB with atomic `backup_to()`.
- `src/pm/{cli,sources,deps,env,profiles,sys,toolchains,winget}.cpp` — CLI commands.

## Key Invariants
- Never interpolate untrusted paths into PowerShell or `cmd.exe /C` without `ps_quote()` or `escape_cmd_arg()`.
- Never skip Zip-Slip validation when archive listing fails (must remain fail-closed).
- Never auto-remove `pre-existing` or `external` system runtimes.
- Every MCP JSON-RPC response written to `stdout` must be a single line.
- Keep `src/pm/safe_bridge.cpp` fallbacks aligned with `igris-safe/src/guards.rs`.
