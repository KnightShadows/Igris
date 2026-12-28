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

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LineKind {
    Normal = 0,
    Heading = 1,
    SubHeading = 2,
    Quote = 3,
    Code = 4,
    ListItem = 5,
    TableRow = 6,
    Image = 7,
    RawAnsi = 8,
    Rule = 9,
}

impl LineKind {
    pub fn from_int(v: i32) -> Self {
        match v {
            1 => Self::Heading,
            2 => Self::SubHeading,
            3 => Self::Quote,
            4 => Self::Code,
            5 => Self::ListItem,
            6 => Self::TableRow,
            7 => Self::Image,
            8 => Self::RawAnsi,
            9 => Self::Rule,
            _ => Self::Normal,
        }
    }
}

#[derive(Clone, Debug)]
pub struct PageLine {
    pub kind: LineKind,
    pub text: String,
}

#[derive(Clone, Debug)]
pub struct PageLink {
    pub index: usize,
    pub text: String,
    pub url: String,
}

#[derive(Clone, Debug)]
pub struct VisualFrame {
    pub width: usize,
    pub height: usize, // even pixel height for half-block rendering
    pub rgb: Vec<u8>,  // width * height * 3
}

#[derive(Clone, Debug)]
pub struct PageData {
    pub title: String,
    pub url: String,
    pub status_code: i32,
    pub bytes: usize,
    pub elapsed_ms: f64,
    pub from_cache: bool,
    pub lines: Vec<PageLine>,
    pub links: Vec<PageLink>,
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
    for rel in ["build", "../build"] {
        let candidate = PathBuf::from(rel).join(lib_name);
        if candidate.exists() {
            return Some(candidate);
        }
    }
    if let Ok(home) = std::env::var("USERPROFILE").or_else(|_| std::env::var("HOME")) {
        let installed = PathBuf::from(home).join(".igris").join("bin").join(lib_name);
        if installed.exists() {
            return Some(installed);
        }
    }
    None
}

// ---------- Direct In-Process C ABI FFI Backend ----------

type CreateFn = unsafe extern "C" fn() -> u64;
type DestroyFn = unsafe extern "C" fn(u64);
type NavigateExFn = unsafe extern "C" fn(u64, *const c_char, c_int, c_int, c_int) -> *const c_char;
type SearchFn = unsafe extern "C" fn(u64, *const c_char) -> *const c_char;
type SimpleFn = unsafe extern "C" fn(u64) -> *const c_char;
type ToggleBookmarkFn = unsafe extern "C" fn(u64, *const c_char, *const c_char) -> c_int;
type SavePageFn = unsafe extern "C" fn(u64, *const c_char) -> *const c_char;
type RenderRgb24Fn = unsafe extern "C" fn(
    u64,
    *const c_char,
    c_int,
    c_int,
    *mut c_int,
    *mut c_int,
) -> *const u8;
type RenderSixelFn = unsafe extern "C" fn(u64, *const c_char, c_int, c_int) -> *const c_char;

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
    navigate_ex_fn: NavigateExFn,
    search_fn: SearchFn,
    bookmarks_fn: SimpleFn,
    history_fn: SimpleFn,
    downloads_fn: SimpleFn,
    cookies_fn: Option<SimpleFn>,
    status_fn: SimpleFn,
    toggle_bookmark_fn: ToggleBookmarkFn,
    save_page_fn: Option<SavePageFn>,
    render_rgb24_fn: Option<RenderRgb24Fn>,
    render_sixel_fn: Option<RenderSixelFn>,
}

impl FfiBackend {
    fn try_load(path: &Path) -> Option<Self> {
        unsafe {
            let lib = dynlib::DynLib::open(path)?;
            let create_fn: CreateFn = std::mem::transmute(lib.symbol("igris_engine_create")?);
            let destroy_fn: DestroyFn = std::mem::transmute(lib.symbol("igris_engine_destroy")?);
            let navigate_ex_fn: NavigateExFn =
                std::mem::transmute(lib.symbol("igris_engine_navigate_ex")?);
            let search_fn: SearchFn = std::mem::transmute(lib.symbol("igris_engine_search")?);
            let bookmarks_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_bookmarks")?);
            let history_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_history")?);
            let downloads_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_downloads")?);
            let cookies_fn: Option<SimpleFn> = lib
                .symbol("igris_engine_cookies")
                .map(|p| std::mem::transmute(p));
            let status_fn: SimpleFn = std::mem::transmute(lib.symbol("igris_engine_status")?);
            let toggle_bookmark_fn: ToggleBookmarkFn =
                std::mem::transmute(lib.symbol("igris_engine_toggle_bookmark")?);
            let save_page_fn: Option<SavePageFn> = lib
                .symbol("igris_engine_save_page")
                .map(|p| std::mem::transmute(p));
            let render_rgb24_fn: Option<RenderRgb24Fn> = lib
                .symbol("igris_engine_render_rgb24")
                .map(|p| std::mem::transmute(p));
            let render_sixel_fn: Option<RenderSixelFn> = lib
                .symbol("igris_engine_render_sixel")
                .map(|p| std::mem::transmute(p));

            let handle = create_fn();
            if handle == 0 {
                return None;
            }
            Some(Self {
                _lib: lib,
                handle,
                destroy_fn,
                navigate_ex_fn,
                search_fn,
                bookmarks_fn,
                history_fn,
                downloads_fn,
                cookies_fn,
                status_fn,
                toggle_bookmark_fn,
                save_page_fn,
                render_rgb24_fn,
                render_sixel_fn,
            })
        }
    }

    fn cstr_to_string(ptr: *const c_char) -> String {
        if ptr.is_null() {
            return String::new();
        }
        unsafe { CStr::from_ptr(ptr).to_string_lossy().into_owned() }
    }

    fn navigate_ex(
        &mut self,
        url: &str,
        wrap_width: i32,
        force_fresh: bool,
        incognito: bool,
    ) -> Result<PageData, String> {
        let cu = CString::new(url).map_err(|e| e.to_string())?;
        let raw = unsafe {
            Self::cstr_to_string((self.navigate_ex_fn)(
                self.handle,
                cu.as_ptr(),
                wrap_width,
                if force_fresh { 1 } else { 0 },
                if incognito { 1 } else { 0 },
            ))
        };
        parse_navigate_ex(&raw, url)
    }

    fn search(&mut self, query: &str) -> Result<String, String> {
        let cq = CString::new(query).map_err(|e| e.to_string())?;
        Ok(unsafe { Self::cstr_to_string((self.search_fn)(self.handle, cq.as_ptr())) })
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

    fn cookies(&mut self) -> Result<String, String> {
        if let Some(f) = self.cookies_fn {
            Ok(unsafe { Self::cstr_to_string(f(self.handle)) })
        } else {
            Ok("No cookies stored.".to_string())
        }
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

    fn save_page(&mut self, url: &str) -> Result<String, String> {
        if let Some(f) = self.save_page_fn {
            let cu = CString::new(url).map_err(|e| e.to_string())?;
            Ok(unsafe { Self::cstr_to_string(f(self.handle, cu.as_ptr())) })
        } else {
            Err("Save page unavailable".to_string())
        }
    }

    fn render_sixel(&mut self, url: &str, max_px_w: i32, max_px_h: i32) -> Result<String, String> {
        let Some(f) = self.render_sixel_fn else {
            return Err("Sixel renderer unavailable in igris_ffi.dll".to_string());
        };
        let cu = CString::new(url).map_err(|e| e.to_string())?;
        let ptr = unsafe { f(self.handle, cu.as_ptr(), max_px_w, max_px_h) };
        if ptr.is_null() {
            return Err("Failed to capture visual page".to_string());
        }
        Ok(unsafe { Self::cstr_to_string(ptr) })
    }

    fn render_visual(
        &mut self,
        url: &str,
        max_cols: i32,
        max_rows: i32,
    ) -> Result<VisualFrame, String> {
        let Some(f) = self.render_rgb24_fn else {
            return Err("Visual renderer unavailable in igris_ffi.dll".to_string());
        };
        let cu = CString::new(url).map_err(|e| e.to_string())?;
        let mut out_w: c_int = 0;
        let mut out_h: c_int = 0;
        let ptr = unsafe { f(self.handle, cu.as_ptr(), max_cols, max_rows, &mut out_w, &mut out_h) };
        if ptr.is_null() || out_w <= 0 || out_h <= 0 {
            return Err("Obscura failed to capture visual viewport".to_string());
        }
        let w = out_w as usize;
        let h = out_h as usize;
        let len = w * h * 3;
        let rgb = unsafe { std::slice::from_raw_parts(ptr, len).to_vec() };
        Ok(VisualFrame { width: w, height: h, rgb })
    }
}

impl Drop for FfiBackend {
    fn drop(&mut self) {
        unsafe {
            (self.destroy_fn)(self.handle);
        }
    }
}

fn parse_navigate_ex(raw: &str, fallback_url: &str) -> Result<PageData, String> {
    if let Some(err) = raw.strip_prefix("ERR\t") {
        return Err(err.trim().to_string());
    }
    if raw.starts_with("Error:") {
        return Err(raw.trim().to_string());
    }

    let mut page = PageData {
        title: fallback_url.to_string(),
        url: fallback_url.to_string(),
        status_code: 0,
        bytes: 0,
        elapsed_ms: 0.0,
        from_cache: false,
        lines: Vec::new(),
        links: Vec::new(),
    };

    for line in raw.lines() {
        if line == "OK" || line.is_empty() {
            continue;
        }
        if let Some(v) = line.strip_prefix("TITLE\t") {
            if !v.trim().is_empty() {
                page.title = v.trim().to_string();
            }
        } else if let Some(v) = line.strip_prefix("URL\t") {
            if !v.trim().is_empty() {
                page.url = v.trim().to_string();
            }
        } else if let Some(v) = line.strip_prefix("META\t") {
            let parts: Vec<&str> = v.split('\t').collect();
            if parts.len() >= 4 {
                page.status_code = parts[0].parse().unwrap_or(0);
                page.bytes = parts[1].parse().unwrap_or(0);
                page.elapsed_ms = parts[2].parse().unwrap_or(0.0);
                page.from_cache = parts[3].trim() == "1";
            }
        } else if let Some(v) = line.strip_prefix("LINE\t") {
            if let Some((k, text)) = v.split_once('\t') {
                let kind = LineKind::from_int(k.parse().unwrap_or(0));
                page.lines.push(PageLine {
                    kind,
                    text: text.to_string(),
                });
            }
        } else if let Some(v) = line.strip_prefix("LINK\t") {
            let parts: Vec<&str> = v.splitn(3, '\t').collect();
            if parts.len() == 3 {
                page.links.push(PageLink {
                    index: parts[0].parse().unwrap_or(page.links.len() + 1),
                    text: parts[1].to_string(),
                    url: parts[2].to_string(),
                });
            }
        }
    }
    Ok(page)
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
                "clientInfo": { "name": "igris-ui", "version": "0.3.0" },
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

        if let Some(lib_path) = find_ffi_library() {
            if let Some(ffi) = FfiBackend::try_load(&lib_path) {
                return Ok(Self {
                    bin_path,
                    backend: Backend::Ffi(ffi),
                });
            }
        }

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

    pub fn navigate(
        &mut self,
        url: &str,
        wrap_width: i32,
        force_fresh: bool,
        incognito: bool,
    ) -> Result<PageData, String> {
        match &mut self.backend {
            Backend::Ffi(f) => f.navigate_ex(url, wrap_width, force_fresh, incognito),
            Backend::Mcp(m) => {
                let raw = m.call_tool("igris_navigate", json!({ "url": url }))?;
                if raw.starts_with("Error:") {
                    return Err(raw);
                }
                let mut lines_iter = raw.lines();
                let title = lines_iter.next().unwrap_or(url).trim().to_string();
                let resolved_url = lines_iter.next().unwrap_or(url).trim().to_string();
                let lines = lines_iter
                    .map(|l| PageLine {
                        kind: LineKind::Normal,
                        text: l.to_string(),
                    })
                    .collect();
                Ok(PageData {
                    title: if title.is_empty() { url.to_string() } else { title },
                    url: if resolved_url.is_empty() {
                        url.to_string()
                    } else {
                        resolved_url
                    },
                    status_code: 200,
                    bytes: 0,
                    elapsed_ms: 0.0,
                    from_cache: false,
                    lines,
                    links: Vec::new(),
                })
            }
        }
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
            if cur_url.is_empty()
                && (trimmed.starts_with("http://") || trimmed.starts_with("https://"))
            {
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

    pub fn cookies(&mut self) -> Result<Vec<ListEntry>, String> {
        let raw = match &mut self.backend {
            Backend::Ffi(f) => f.cookies()?,
            Backend::Mcp(_) => "No cookies stored.".to_string(),
        };
        Ok(parse_arrow_list(&raw))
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
            Backend::Mcp(_) => Err("Bookmark toggle requires direct FFI link".to_string()),
        }
    }

    pub fn save_page(&mut self, url: &str) -> Result<String, String> {
        match &mut self.backend {
            Backend::Ffi(f) => f.save_page(url),
            Backend::Mcp(_) => Err("Save page requires direct FFI link".to_string()),
        }
    }

    pub fn render_sixel(&mut self, url: &str, max_px_w: i32, max_px_h: i32) -> Result<String, String> {
        match &mut self.backend {
            Backend::Ffi(f) => f.render_sixel(url, max_px_w, max_px_h),
            Backend::Mcp(_) => Err("Sixel mode requires direct FFI link".to_string()),
        }
    }

    pub fn render_visual(
        &mut self,
        url: &str,
        max_cols: i32,
        max_rows: i32,
    ) -> Result<VisualFrame, String> {
        match &mut self.backend {
            Backend::Ffi(f) => f.render_visual(url, max_cols, max_rows),
            Backend::Mcp(_) => Err("Visual mode requires direct FFI link".to_string()),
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_parse_navigate_ex_ok() {
        let sample = "OK\n\
TITLE\tExample Domain\n\
URL\thttps://example.com\n\
META\t200\t1256\t42.5\t1\n\
LINE\t1\tExample Domain\n\
LINE\t0\tThis domain is for use in illustrative examples.\n\
LINE\t5\t- [1] More information\n\
LINK\t1\tMore information\thttps://www.iana.org/domains/example\n";

        let page = parse_navigate_ex(sample, "https://fallback").expect("should parse OK");
        assert_eq!(page.title, "Example Domain");
        assert_eq!(page.url, "https://example.com");
        assert_eq!(page.status_code, 200);
        assert_eq!(page.bytes, 1256);
        assert!(page.from_cache);
        assert_eq!(page.lines.len(), 3);
        assert_eq!(page.lines[0].kind, LineKind::Heading);
        assert_eq!(page.links.len(), 1);
        assert_eq!(page.links[0].url, "https://www.iana.org/domains/example");
    }

    #[test]
    fn test_parse_navigate_ex_err() {
        let err = parse_navigate_ex("ERR\tConnection failed", "https://bad").unwrap_err();
        assert!(err.contains("Connection failed"));
    }

    #[test]
    fn test_ffi_direct_engine_roundtrip() {
        let mut client = EngineClient::spawn().expect("EngineClient should start");
        assert_eq!(client.mode_label(), "FFI Direct");
        let st = client.status();
        assert!(st.contains("bookmarks=") && st.contains("ads_blocked="));

        // Ensure bookmark toggle adds and cleans up cleanly
        let test_url = "https://igris-selftest.invalid/page";
        let added = client
            .toggle_bookmark("Igris Self Test", test_url)
            .expect("toggle add");
        assert!(added);
        let bms = client.bookmarks().expect("list bookmarks");
        assert!(bms.iter().any(|b| b.target == test_url));
        let removed = client
            .toggle_bookmark("Igris Self Test", test_url)
            .expect("toggle remove");
        assert!(!removed);

        // Save page with empty URL and no page loaded should return an error cleanly
        let save_res = client.save_page("").expect("ffi save_page call");
        assert!(save_res.starts_with("Error:"));

        // Listing endpoints must succeed without crashing
        let _ = client.history().expect("history");
        let _ = client.downloads().expect("downloads");
        let _ = client.cookies().expect("cookies");
    }
}
