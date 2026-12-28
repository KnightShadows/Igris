# IGRIS Command Reference

Complete CLI reference for **IGRIS v0.2.0** — Intelligent Windows Package, Dependency & System Manager.

---

## Global Commands

| Command | Description |
|---|---|
| `igris --help` / `help` | Show CLI usage |
| `igris --version` / `-v` | Show version and tagline |
| `igris doctor` | Check admin status, WinGet, Rust `igris_safe.dll`, SQLite DB integrity, and detected runtimes |
| `igris history [--json]` | Show recent install, upgrade, uninstall, and profile operations |
| `igris db backup [file]` | Snapshot `igris_pm.db` (defaults to `~/.igris/igris_pm.backup.db`) |
| `igris db restore <file>` | Restore `igris_pm.db` from a backup snapshot |

---

## Package Management

| Command | Description |
|---|---|
| `igris search <query> [--json] [--online]` | Parallel search across WinGet, Scoop, Chocolatey, and GitHub (`--online`) |
| `igris install <pkg\|id\|url\|file> [options]` | Install via WinGet (fallback Scoop/Choco), or directly install URL/EXE/MSI/ZIP/PS1 |
| `igris install-file <path\|url> [options]` | Universal installer with Rust SHA-256 & Zip-Slip validation |
| `igris uninstall <pkg\|id>` | Uninstall using the package's recorded source (preserves shared runtimes) |
| `igris upgrade <pkg\|id> \| --all` | Upgrade one or all packages |
| `igris list [--igris-only] [--json]` | List installed packages |
| `igris info <pkg\|id>` | Show detailed WinGet package metadata |
| `igris outdated [--json]` | Show available upgrades |
| `igris sync` | Sync `igris_pm.db` with actually installed WinGet packages & runtimes |
| `igris sources` | Show all detected package managers (`winget`, `scoop`, `choco`, `brew`, `apt`, `dnf`, `pacman`, `flatpak`, `github`) |

### `install` / `install-file` Flags
- `--id <pkg_id>` / `-e` — install an exact WinGet package ID
- `--version <ver>` — pin a specific WinGet version
- `--sha256 <hex>` — verify file SHA-256 via `igris_safe.dll` (aborts on mismatch)
- `--require-signed` — block unsigned/invalid `.exe`/`.msi` installers (Authenticode check)
- `--name <name>` — custom package name in `igris_pm.db`
- `--dir <dest>` — extraction directory for `.zip` portable apps
- `--allow-script` — required to execute `.ps1` scripts
- `--quiet` / `-q` — minimal output

---

## Intelligent Dependencies & Runtimes

| Command | Description |
|---|---|
| `igris deps check` | List all tracked runtimes, reference counts, and ownership (`pre-existing` / `external` / `igris-managed`) |
| `igris deps tree <pkg>` | Show dependencies linked to a package |
| `igris deps why <dep>` | Show why a dependency is registered |
| `igris deps reverse <dep>` | Show all packages referencing a runtime |
| `igris deps cleanup` | Show unused `igris-managed` dependencies safe for removal (never removes `pre-existing`/`external`) |

---

## Environment & PATH Management

| Command | Description |
|---|---|
| `igris env path` | List User PATH and System PATH entries with `[OK]`, `[BROKEN]`, and `[DUP]` status |
| `igris env doctor` | Full PATH audit with summary counts |
| `igris env clean [--dry-run] [-y]` | Backup User PATH to `~/.igris/path_backup.txt` and remove broken/duplicate entries |
| `igris env get <NAME>` | Print an environment variable value |
| `igris env add-path <dir> [--dry-run]` | Safely append an existing directory to User PATH (`HKCU\Environment`) |

---

## Reproducible Profiles

| Command | Description |
|---|---|
| `igris profile list` | List saved profiles |
| `igris profile create <name> [desc]` | Create a new profile |
| `igris profile add <name> <pkg_id>` | Add a package to a profile |
| `igris profile remove <name> <pkg_id>` | Remove a package from a profile |
| `igris profile show <name>` | Print profile JSON |
| `igris profile install <name>` | Install all packages in a profile |
| `igris profile export <name> [file.json]` | Export profile to JSON |
| `igris profile import <file.json>` | Import profile from JSON |
| `igris profile delete <name>` | Delete a profile |

---

## Windows System Management (`igris sys`)

| Command | Description |
|---|---|
| `igris sys info` | Show hostname, OS, CPU threads, free/total RAM, uptime, and admin status |
| `igris sys disk` | Show free/total space and % used for every drive |
| `igris sys ports [filter]` | List active listening TCP/UDP ports and PIDs (or filter by port) |
| `igris sys ps [filter]` | List running processes (optionally filtered by name) |
| `igris sys kill <pid\|image.exe>` | Force-terminate a process by PID or name |
| `igris sys services [filter]` | List Windows services (optionally filtered) |
| `igris sys startup` | List User (`HKCU`) and System (`HKLM`) startup programs |
| `igris sys fw [filter]` | List Windows Firewall rules (optionally filtered) |
| `igris sys ip` | Show network adapter IP configuration |
| `igris sys clean [--dry-run] [-y]` | Preview or clean stale files inside `%TEMP%` (skips locked/in-use files) |

---

## Fast HTTP/HTTPS CLI (`igris fetch`)

Powered by IGRIS's own persistent HTTP/2 engine (**WinHTTP** on Windows, **`libcurl`** on Linux/macOS) with `IGRIS/0.2.0` User-Agent and Rust `igris_safe` URL validation.

| Flag | Description |
|---|---|
| `-X, --method <VERB>` | `GET`, `POST`, `PUT`, `PATCH`, `DELETE`, `HEAD` |
| `-H, --header "K: V"` | Add custom HTTP header (repeatable) |
| `-d, --data <body\|@file>` | Request body (auto-sets `application/json` for `{...}`/`[...]`) |
| `-o, --output <file>` | Binary-safe download to file (up to 256 MB) |
| `-C, --continue` | Resume partial download using HTTP `Range` (`206 Partial Content`) |
| `-i, --include` | Include raw HTTP response headers in stdout |
| `-I, --head` | Send `HEAD` request and print headers only |
| `-f, --fail` | Exit with code `22` on HTTP >= 400 |
| `-s, --silent` | Suppress stderr transfer summary |
| `-t, --timeout <sec>` | Request timeout in seconds (default: `30`) |
| `--no-adblock` | Disable built-in ad/tracker blocklist |

---

## Security & Developer Utilities

| Command | Description |
|---|---|
| `igris hash <file>` | Compute lowercase hex SHA-256 via pure memory-safe Rust (`igris_safe.dll`) |
| `igris git <args...>` | Run any Git command safely via `CreateProcessA` / `fork`+`execvp` (prompts `igris install Git.Git` if missing) |
| `igris js\|npm <args...>` | Run JS tooling with auto-selected fastest binary: `bun` → `pnpm` → `npm` |
| `igris py\|pip\|uv <args...>` | Run Python tooling with auto-selected fastest binary: `uv` → `pip` |
| `igris cpp\|beru <args...>` | Run C++ tooling via `beru` |
| `igris rs\|cargo <args...>` | Run Rust tooling via `cargo` |
| `igris new <cpp\|rs\|py\|js> <name>` | Scaffold a new project via `beru init`, `cargo new`, `uv init`, or `bun init -y` |
| `igris completions <pwsh\|bash\|zsh\|fish>` | Print shell tab-completion script |
| `igris web <query>` | Quick DuckDuckGo Instant Answer lookup over native HTTP/2 |
| `igris self-update` | Download & apply latest `KnightShadows/Igris` release |
| `igris fetch --urls file.txt` | Parallel batch downloads via `std::async` + HTTP/2 |
