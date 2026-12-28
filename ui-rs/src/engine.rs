use std::ffi::{CStr, CString};
use std::io::{BufRead, BufReader, Write};
use std::os::raw::{c_char, c_int};
use std::path::{Path, PathBuf};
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

pub fn find_igris_binary() -> PathBuf {
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            let candidate = dir.join(if cfg!(windows) { "igris.exe" } else { "igris" });
            if candidate.exists() {
                return candidate;
            }
        }
    }
    let build_candidate = PathBuf::from(if cfg!(windows) {
        "build/igris.exe"
    } else {
        "build/igris"
    });
    if build_candidate.exists() {
        return build_candidate;
    }
    PathBuf::from(if cfg!(windows) { "igris.exe" } else { "igris" })
}

fn find_ffi_library() -> Option<PathBuf> {
    let lib_name = if cfg!(windows) {
        "igris_ffi.dll"
    } else if cfg!(target_os = "macos") {
        "libigris_ffi.dylib"
    } else {
        "libigris_ffi.so"
    };

    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            let candidate = dir.join(lib_name);
            if candidate.exists() {
                return Some(candidate);
            }
        }
    }
    let build_candidate = PathBuf::from("build").join(lib_name);
    if build_candidate.exists() {
        return Some(build_candidate);
    }
    None
}

// ---------- Direct In-Process C ABI FFI Backend (Zero Subprocess / Zero JSON) ----------

type CreateFn = unsafe extern "C" fn() -> u64;
type DestroyFn = unsafe extern "C" fn(u64);
type NavigateFn = unsafe extern "C" fn(u64, *const c_char, c_int) -> *const c_char;
type SearchFn = unsafe extern "C" fn(u64, *const c_char) -> *const c_char;
type SimpleFn = unsafe extern "C" fn(u64) -> *const c_char;
type ToggleBookmarkFn = unsafe extern "C" fn(u64, *const c_char, *const c_char) -> c_int;

#[cfg(windows)]
mod dynlib {
    use std::ffi::{c_void, CString};
    use std::os::windows::ffi::OsStrExt;
    use std::path::Path;

    extern "system" {
        fn LoadLibraryW(name: *const u16) -> *mut c_void;
        fn GetProcAddress(module: *mut c_void, proc_name: *const i8) -> *mut c_void;
        fn FreeLibrary(module: *mut c_void) -> i32;
    }

    pub struct DynLib {
        handle: *mut c_void,
    }

    impl DynLib {
        pub unsafe fn open(path: &Path) -> Option<Self> {
            let wide: Vec<u16> = path.as_os_str().encode_wide().chain(Some(0)).collect();
            let handle = LoadLibraryW(wide.as_ptr());
            if handle.is_null() {
                None
            } else {
                Some(Self { handle })
            }
        }

        pub unsafe fn symbol(&self, name: &str) -> Option<*mut c_void> {
            let cname = CString::new(name).ok()?;
            let ptr = GetProcAddress(self.handle, cname.as_ptr());
            if ptr.is_null() {
                None
            } else {
                Some(ptr)
            }
        }
    }

    impl Drop for DynLib {
        fn drop(&mut self) {
            unsafe {
                if !self.handle.is_null() {
                    FreeLibrary(self.handle);
                }
            }
        }
    }
}

#[cfg(unix)]
mod dynlib {
    use std::ffi::{c_void, CString};
    use std::os::unix::ffi::OsStrExt;
    use std::path::Path;

    const RTLD_NOW: i32 = 2;

    extern "C" {
        fn dlopen(filename: *const i8, flag: i32) -> *mut c_void;
        fn dlsym(handle: *mut c_void, symbol: *const i8) -> *mut c_void;
        fn dlclose(handle: *mut c_void) -> i32;
    }

    pub struct DynLib {
        handle: *mut c_void,
    }

    impl DynLib {
        pub unsafe fn open(path: &Path) -> Option<Self> {
            let cpath = CString::new(path.as_os_str().as_bytes()).ok()?;
            let handle = dlopen(cpath.as_ptr(), RTLD_NOW);
            if handle.is_null() {
                None
            } else {
                Some(Self { handle })
            }
        }

        pub unsafe fn symbol(&self, name: &str) -> Option<*mut c_void> {
            let cname = CString::new(name).ok()?;
            let ptr = dlsym(self.handle, cname.as_ptr());
            if ptr.is_null() {
                None
            } else {
                Some(ptr)
            }
        }
    }

    impl Drop for DynLib {
        fn drop(&mut self) {
            unsafe {
                if !self.handle.is_null() {
                    dlclose(self.handle);
                }
            }
        }
    }
}

struct FfiBackend {
    _lib: dynlib::DynLib,
    handle: u64,
    destroy_fn: DestroyFn,
    navigate_fn: NavigateFn,
    search_fn: SearchFn,
    bookmarks_fn: SimpleFn,
    history_fn: SimpleFn,
    downloads_fn: SimpleFn,
    status_fn: SimpleFn,
    toggle_bookmark_fn: ToggleBookmarkFn,
}

impl FfiBackend {
    fn try_load(path: &Path) -> Option<Self> {
        unsafe {
            let lib = dynlib::DynLib::open(path)?;
            let create_fn: CreateFn = std::mem::transmute(lib.symbol("igris_engine_create")?);
            let destroy_fn: DestroyFn = std::mem::transmute(lib.symbol("igris_engine_destroy")?);
            let navigate_fn: NavigateFn = std::mem::transmute(lib.symbol("igris_engine_navigate")?);
            let search_fn: SearchFn = std::mem::transmute(lib.symbol("igris_engine_search")?);
            let bookmarks_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_bookmarks")?);
            let history_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_history")?);
            let downloads_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_downloads")?);
            let status_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_status")?);
            let toggle_bookmark_fn: ToggleBookmarkFn =
                std::mem::transmute(lib.symbol("igris_engine_toggle_bookmark")?);

            let handle = create_fn();
            if handle == 0 {
                return None;
            }
            Some(Self {
                _lib: lib,
                handle,
                destroy_fn,
                navigate_fn,
                search_fn,
                bookmarks_fn,
                history_fn,
                downloads_fn,
                status_fn,
                toggle_bookmark_fn,
            })
        }
    }

    fn cstr_to_string(ptr: *const c_char) -> String {
        if ptr.is_null() {
            return String::new();
        }
        unsafe { CStr::from_ptr(ptr).to_string_lossy().into_owned() }
    }

    fn navigate(&mut self, url: &str) -> Result<String, String> {
        let cu = CString::new(url).map_err(|e| e.to_string())?;
        let raw = unsafe { Self::cstr_to_string((self.navigate_fn)(self.handle, cu.as_ptr(), 88)) };
        Ok(raw)
    }

    fn search(&mut self, query: &str) -> Result<String, String> {
        let cq = CString::new(query).map_err(|e| e.to_string())?;
        let raw = unsafe { Self::cstr_to_string((self.search_fn)(self.handle, cq.as_ptr())) };
        Ok(raw)
    }

    fn bookmarks(&mut self) -> Result<String, String> {
        Ok(unsafe { Self::cstr_to_string((self.bookmarks_fn)(self.handle)) })
    }

    fn history(&mut self) -> Result<String, String> {
        Ok(unsafe { Self::cstr_to_string((self.history_fn)(self.handle)) })
    }

    fn downloads(&mut self) -> Result<String, String> {
        Ok(unsafe { Self::cstr_to_string((self.downloads_fn)(self.handle)) })
    }

    fn status(&mut self) -> String {
        unsafe { Self::cstr_to_string((self.status_fn)(self.handle)) }
    }

    fn toggle_bookmark(&mut self, title: &str, url: &str) -> Result<bool, String> {
        let ct = CString::new(title).map_err(|e| e.to_string())?;
        let cu = CString::new(url).map_err(|e| e.to_string())?;
        let added = unsafe { (self.toggle_bookmark_fn)(self.handle, ct.as_ptr(), cu.as_ptr()) };
        Ok(added != 0)
    }
}

impl Drop for FfiBackend {
    fn drop(&mut self) {
        unsafe {
            (self.destroy_fn)(self.handle);
        }
    }
}

// ---------- Fallback MCP JSON-RPC Backend ----------

struct McpBackend {
    child: Child,
    stdin: ChildStdin,
    stdout: BufReader<ChildStdout>,
    next_id: u64,
}

impl McpBackend {
    fn spawn(bin_path: &Path) -> Result<Self, String> {
        let mut child = Command::new(bin_path)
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

        let mut mcp = Self {
            child,
            stdin,
            stdout: BufReader::new(stdout),
            next_id: 1,
        };
        let _ = mcp.request(
            "initialize",
            json!({
                "protocolVersion": "2024-11-05",
                "clientInfo": { "name": "igris-ui", "version": "0.2.0" },
                "capabilities": {}
            }),
        )?;
        Ok(mcp)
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
}

impl Drop for McpBackend {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

enum Backend {
    Ffi(FfiBackend),
    Mcp(McpBackend),
}

pub struct EngineClient {
    bin_path: PathBuf,
    backend: Backend,
}

impl EngineClient {
    pub fn spawn() -> Result<Self, String> {
        let bin_path = find_igris_binary();

        // Prefer direct in-process C++ FFI link (`igris_ffi.dll` / `.so` / `.dylib`)
        if let Some(lib_path) = find_ffi_library() {
            if let Some(ffi) = FfiBackend::try_load(&lib_path) {
                return Ok(Self {
                    bin_path,
                    backend: Backend::Ffi(ffi),
                });
            }
        }

        // Fallback to `igris mcp` stdio JSON-RPC
        let mcp = McpBackend::spawn(&bin_path)?;
        Ok(Self {
            bin_path,
            backend: Backend::Mcp(mcp),
        })
    }

    pub fn binary_path(&self) -> &PathBuf {
        &self.bin_path
    }

    pub fn mode_label(&self) -> &'static str {
        match self.backend {
            Backend::Ffi(_) => "FFI Direct",
            Backend::Mcp(_) => "MCP Stdio",
        }
    }

    pub fn navigate(&mut self, url: &str) -> Result<(String, Vec<String>), String> {
        let raw = match &mut self.backend {
            Backend::Ffi(f) => f.navigate(url)?,
            Backend::Mcp(m) => m.call_tool("igris_navigate", json!({ "url": url }))?,
        };
        if raw.starts_with("Error:") {
            return Err(raw);
        }
        let mut lines = raw.lines();
        let title = lines.next().unwrap_or(url).trim().to_string();
        let _echo_url = lines.next();
        let body: Vec<String> = lines.map(|l| l.to_string()).collect();
        Ok((if title.is_empty() { url.to_string() } else { title }, body))
    }

    pub fn search(&mut self, query: &str) -> Result<Vec<SearchResult>, String> {
        let raw = match &mut self.backend {
            Backend::Ffi(f) => f.search(query)?,
            Backend::Mcp(m) => m.call_tool("igris_search", json!({ "query": query }))?,
        };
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
        let raw = match &mut self.backend {
            Backend::Ffi(f) => f.bookmarks()?,
            Backend::Mcp(m) => m.call_tool("igris_bookmarks", json!({}))?,
        };
        Ok(parse_arrow_list(&raw))
    }

    pub fn history(&mut self) -> Result<Vec<ListEntry>, String> {
        let raw = match &mut self.backend {
            Backend::Ffi(f) => f.history()?,
            Backend::Mcp(m) => m.call_tool("igris_history", json!({}))?,
        };
        Ok(parse_arrow_list(&raw))
    }

    pub fn downloads(&mut self) -> Result<Vec<ListEntry>, String> {
        let raw = match &mut self.backend {
            Backend::Ffi(f) => f.downloads()?,
            Backend::Mcp(m) => m.call_tool("igris_downloads", json!({}))?,
        };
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
        match &mut self.backend {
            Backend::Ffi(f) => f.status(),
            Backend::Mcp(m) => m
                .call_tool("igris_status", json!({}))
                .unwrap_or_else(|_| "engine offline".to_string()),
        }
    }

    pub fn toggle_bookmark(&mut self, title: &str, url: &str) -> Result<bool, String> {
        match &mut self.backend {
            Backend::Ffi(f) => f.toggle_bookmark(title, url),
            Backend::Mcp(_) => Err("Bookmark toggle requires direct FFI link (igris_ffi.dll)".to_string()),
        }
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
