use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};

use serde_json::{json, Value};

#[derive(Clone, Debug)]
pub struct SearchResult {
    pub index: usize,
    pub title: String,
    pub url: String,
    pub snippet: String,
}

#[derive(Clone, Debug)]
pub struct ListEntry {
    pub label: String,
    pub target: String,
}

pub struct EngineClient {
    bin_path: PathBuf,
    child: Child,
    stdin: ChildStdin,
    stdout: BufReader<ChildStdout>,
    next_id: u64,
}

pub fn find_igris_binary() -> PathBuf {
    // 1. Sibling of current executable
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            let candidate = dir.join(if cfg!(windows) { "igris.exe" } else { "igris" });
            if candidate.exists() {
                return candidate;
            }
        }
    }
    // 2. Local build/ directory
    let build_candidate = PathBuf::from(if cfg!(windows) {
        "build/igris.exe"
    } else {
        "build/igris"
    });
    if build_candidate.exists() {
        return build_candidate;
    }
    // 3. Fallback to PATH
    PathBuf::from(if cfg!(windows) { "igris.exe" } else { "igris" })
}

impl EngineClient {
    pub fn spawn() -> Result<Self, String> {
        let bin_path = find_igris_binary();
        let mut child = Command::new(&bin_path)
            .arg("mcp")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| format!("Failed to start '{} mcp': {}", bin_path.display(), e))?;

        let stdin = child
            .stdin
            .take()
            .ok_or_else(|| "Failed to open engine stdin".to_string())?;
        let stdout = child
            .stdout
            .take()
            .ok_or_else(|| "Failed to open engine stdout".to_string())?;

        let mut client = Self {
            bin_path,
            child,
            stdin,
            stdout: BufReader::new(stdout),
            next_id: 1,
        };
        let _ = client.request(
            "initialize",
            json!({
                "protocolVersion": "2024-11-05",
                "clientInfo": { "name": "igris-ui", "version": "0.1.0" },
                "capabilities": {}
            }),
        )?;
        Ok(client)
    }

    pub fn binary_path(&self) -> &PathBuf {
        &self.bin_path
    }

    fn request(&mut self, method: &str, params: Value) -> Result<Value, String> {
        let id = self.next_id;
        self.next_id += 1;
        let payload = json!({
            "jsonrpc": "2.0",
            "id": id,
            "method": method,
            "params": params
        });
        let line = serde_json::to_string(&payload).map_err(|e| e.to_string())?;
        writeln!(self.stdin, "{}", line).map_err(|e| format!("Engine write error: {}", e))?;
        self.stdin
            .flush()
            .map_err(|e| format!("Engine flush error: {}", e))?;

        let mut resp = String::new();
        let n = self
            .stdout
            .read_line(&mut resp)
            .map_err(|e| format!("Engine read error: {}", e))?;
        if n == 0 {
            return Err("Igris engine closed unexpectedly".to_string());
        }
        serde_json::from_str(&resp).map_err(|e| format!("Invalid engine JSON: {}", e))
    }

    fn call_tool(&mut self, name: &str, arguments: Value) -> Result<String, String> {
        let v = self.request(
            "tools/call",
            json!({
                "name": name,
                "arguments": arguments
            }),
        )?;
        if let Some(text) = v
            .get("result")
            .and_then(|r| r.get("content"))
            .and_then(|c| c.as_array())
            .and_then(|arr| arr.first())
            .and_then(|item| item.get("text"))
            .and_then(|t| t.as_str())
        {
            Ok(text.to_string())
        } else if let Some(err) = v.get("error").and_then(|e| e.get("message")).and_then(|m| m.as_str()) {
            Err(err.to_string())
        } else {
            Ok(String::new())
        }
    }

    pub fn navigate(&mut self, url: &str) -> Result<(String, Vec<String>), String> {
        let raw = self.call_tool("igris_navigate", json!({ "url": url }))?;
        if raw.starts_with("Error:") {
            return Err(raw);
        }
        let mut lines = raw.lines();
        let title = lines.next().unwrap_or(url).trim().to_string();
        let _echo_url = lines.next(); // second line is resolved url
        let body: Vec<String> = lines.map(|l| l.to_string()).collect();
        Ok((if title.is_empty() { url.to_string() } else { title }, body))
    }

    pub fn search(&mut self, query: &str) -> Result<Vec<SearchResult>, String> {
        let raw = self.call_tool("igris_search", json!({ "query": query }))?;
        if raw.starts_with("Error:") {
            return Err(raw);
        }
        let mut results = Vec::new();
        let mut cur_title = String::new();
        let mut cur_url = String::new();
        let mut cur_snip = String::new();
        let mut cur_idx = 0usize;

        let flush = |out: &mut Vec<SearchResult>,
                     idx: usize,
                     t: &mut String,
                     u: &mut String,
                     s: &mut String| {
            if !t.is_empty() || !u.is_empty() {
                out.push(SearchResult {
                    index: idx,
                    title: std::mem::take(t),
                    url: std::mem::take(u),
                    snippet: std::mem::take(s),
                });
            }
        };

        for line in raw.lines() {
            let trimmed = line.trim();
            if trimmed.is_empty() {
                continue;
            }
            if trimmed.starts_with('[') {
                if let Some(close) = trimmed.find(']') {
                    flush(&mut results, cur_idx, &mut cur_title, &mut cur_url, &mut cur_snip);
                    cur_idx = trimmed[1..close].parse().unwrap_or(results.len() + 1);
                    cur_title = trimmed[close + 1..].trim().to_string();
                    continue;
                }
            }
            if cur_url.is_empty() && (trimmed.starts_with("http://") || trimmed.starts_with("https://")) {
                cur_url = trimmed.to_string();
            } else if !cur_snip.is_empty() {
                cur_snip.push(' ');
                cur_snip.push_str(trimmed);
            } else {
                cur_snip = trimmed.to_string();
            }
        }
        flush(&mut results, cur_idx, &mut cur_title, &mut cur_url, &mut cur_snip);
        Ok(results)
    }

    pub fn bookmarks(&mut self) -> Result<Vec<ListEntry>, String> {
        let raw = self.call_tool("igris_bookmarks", json!({}))?;
        Ok(parse_arrow_list(&raw))
    }

    pub fn history(&mut self) -> Result<Vec<ListEntry>, String> {
        let raw = self.call_tool("igris_history", json!({}))?;
        Ok(parse_arrow_list(&raw))
    }

    pub fn downloads(&mut self) -> Result<Vec<ListEntry>, String> {
        let raw = self.call_tool("igris_downloads", json!({}))?;
        let mut out = Vec::new();
        for line in raw.lines() {
            let t = line.trim();
            if t.is_empty() || t == "No downloads saved." {
                continue;
            }
            if let Some((left, right)) = t.split_once(" <- ") {
                out.push(ListEntry {
                    label: left.trim().to_string(),
                    target: right.trim().to_string(),
                });
            } else {
                out.push(ListEntry {
                    label: t.to_string(),
                    target: String::new(),
                });
            }
        }
        Ok(out)
    }

    pub fn status(&mut self) -> String {
        self.call_tool("igris_status", json!({}))
            .unwrap_or_else(|_| "engine offline".to_string())
    }
}

fn parse_arrow_list(raw: &str) -> Vec<ListEntry> {
    let mut out = Vec::new();
    for line in raw.lines() {
        let t = line.trim();
        if t.is_empty() || t.starts_with("No ") {
            continue;
        }
        if let Some((left, right)) = t.split_once(" -> ") {
            out.push(ListEntry {
                label: left.trim().to_string(),
                target: right.trim().to_string(),
            });
        } else {
            out.push(ListEntry {
                label: t.to_string(),
                target: String::new(),
            });
        }
    }
    out
}

impl Drop for EngineClient {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}
