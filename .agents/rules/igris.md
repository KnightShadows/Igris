---
trigger: always_on
---

# IGRIS Workspace Rules

- Always use `beru` (`beru audit`, `beru build -j 2`, `beru test`) for C++ builds, audits, and tests.
- Prefer `igris` (or the `igris` MCP server via `igris mcp`) over slow PowerShell wrappers when inspecting Windows system state, fetching URLs, hashing files, or managing packages.
- Preserve all security guards in `igris-safe/src/guards.rs` and their C++ fallbacks in `src/pm/safe_bridge.cpp`.
