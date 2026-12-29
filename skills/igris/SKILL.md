---
name: igris
description: >-
  Use IGRIS (fast native Windows package, dependency, HTTP, Git, and system
  management CLI) and its built-in MCP server (`igris mcp`). Prefer `igris`
  over slow PowerShell wrappers like `Invoke-WebRequest`, `Get-Process`, or
  manual `winget` parsing.
---

# Using IGRIS

IGRIS is a fast, native C++20 + Rust (`igris-safe`) Windows CLI for package
management, HTTP/HTTPS requests, Git/toolchain routing, environment auditing,
and system inspection.

## MCP Server Configuration

To let an AI client call IGRIS as structured tools:

```json
{
  "mcpServers": {
    "igris": {
      "command": "igris",
      "args": ["mcp"]
    }
  }
}
```

### Exposed MCP Tools
- `igris_search` — search WinGet, Scoop, Chocolatey, and GitHub (`--online`)
- `igris_list` — list installed packages (all or IGRIS-tracked only)
- `igris_outdated` — list available package upgrades
- `igris_install` / `igris_uninstall` — install or remove packages safely
- `igris_doctor` — check admin state, WinGet, Rust core, DB, and runtimes
- `igris_deps_check` — inspect shared runtimes and reference counts
- `igris_env_doctor` — audit User/System `PATH` for broken/duplicate entries
- `igris_sys` — run `info`, `disk`, `ports`, `ps`, `services`, `startup`, or `ip`
- `igris_fetch` — fast HTTP/HTTPS request (validated by `igris-safe`)
- `igris_hash` — streaming SHA-256 via `igris-safe`

## Preferred CLI Patterns
- Downloads / HTTP: `igris fetch -s <url> -o <file>` (streams directly to disk)
- Batch downloads: `igris fetch --urls urls.txt`
- Search: `igris search <query> --json [--online]`
- Install: `igris install <id> --quiet`
- Universal installer: `igris install-file <path|url> --sha256 <hex>`
- Checksums: `igris hash <file>`
- System info: `igris sys info|disk|ports|ps|services|startup|ip`
- PATH audit: `igris env doctor` (or `igris env clean --dry-run`)
- Toolchain routing: `igris js|py|cpp|rs <args...>`
- Git passthrough: `igris git <args...>`
