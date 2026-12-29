# AGENTS.md

Instructions for AI coding agents working in **IGRIS**.

## Toolchain Rules
- **C++20:** Always use `beru` (`beru audit`, `beru build -j 2`, `beru test`, `beru run`).
- **Rust (`igris-safe/`):** Use `cargo check`, `cargo test`, and `cargo build --release`.

## Using IGRIS via MCP
This repository exposes a built-in stdio MCP server (`igris mcp`). See `.mcp.json` and `skills/igris/SKILL.md`.

## Safety & Quality Rules
- Escape PowerShell single-quoted literals with `ps_quote()` (`'` → `''`).
- Escape `cmd.exe /C` arguments with `escape_cmd_arg()`.
- Keep archive extraction fail-closed (abort on Zip-Slip listing failure).
- Validate profile names with `is_valid_profile_name()`.
- Preserve `pre-existing` and `external` runtime ownership in `PackageDB`.
- Keep all MCP JSON-RPC responses strictly single-line on `stdout`.
- Run `beru audit` and `beru test` after C++ changes.
