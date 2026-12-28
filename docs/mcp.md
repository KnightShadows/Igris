# Igris Browser MCP Server

`igris mcp` exposes **Igris Browser** as a **Model Context Protocol (MCP)** JSON-RPC 2.0 stdio server for AI agents (Antigravity, Claude Desktop, Cursor, Cline, etc.).

## Client Configuration

### Claude Desktop / Cursor / Antigravity
```json
{
  "mcpServers": {
    "igris-browser": {
      "command": "igris",
      "args": ["mcp"]
    }
  }
}
```

## Available Tools (12)

| Tool | Required Args | Description |
|---|---|---|
| `igris_navigate` | `url` (`force_fresh?`) | Fetch & render a webpage (auto-upgrades JS SPAs via Obscura V8 / Chromium) with HTTP metadata, text, and link count |
| `igris_links` | `url` | Extract all numbered hyperlinks (`[index] text -> url`) |
| `igris_search` | `query` | Search the web via DuckDuckGo |
| `igris_eval_js` | `url`, `script` | Execute JavaScript on a live page via **Obscura (Rust + V8)** |
| `igris_screenshot` | `url` (`output_path?`) | Capture a 1280×720 rendered PNG via headless Chrome/Edge or Obscura |
| `igris_save_page` | `url` | Save a rendered page to `downloads/` and record it in SQLite |
| `igris_bookmark_toggle` | `url` (`title?`) | Add or remove a persistent SQLite bookmark |
| `igris_bookmarks` | — | List saved bookmarks |
| `igris_history` | — | List persistent browsing history |
| `igris_downloads` | — | List saved/downloaded pages |
| `igris_cookies` | — | List stored cookies |
| `igris_status` | — | Get cache, cookie, ad-block shield, and JS engine status |

## Protocol Support
- JSON-RPC 2.0 over `stdio`
- `initialize` (`protocolVersion: "2024-11-05"`, `serverInfo: igris-browser 1.2.0`)
- `notifications/initialized` (silent — no response emitted for notifications without `id`)
- `ping`
- `tools/list` and `tools/call` with `isError` flags and standard `-32601` / `-32602` error codes
