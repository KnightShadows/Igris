# IGRIS Agent Context

- **Goal:** Fast, native Windows command-line system & package manager (one CLI for internet, packages, Git, toolchains, env, and system inspection).
- **Primary entry point:** `src/main.cpp`
- **MCP server:** `src/pm/mcp.{hpp,cpp}` (`igris mcp`)
- **Safety core:** `igris-safe/src/guards.rs` (pure-`std` Rust, `#![forbid(unsafe_code)]`)
- **Build & test:** `beru audit`, `beru build -j 2`, `beru test`
- **Skill guide:** `skills/igris/SKILL.md`
