#![forbid(unsafe_code)]

use std::fs::File;
use std::io::Read;
use std::path::Path;

/// Strict URL validation for downloads and installer inputs.
/// Allows only http/https schemes and rejects control characters, quotes, and backticks.
pub fn validate_url(url: &str) -> bool {
    let trimmed = url.trim();
    if trimmed.is_empty() || trimmed.len() > 4096 {
        return false;
    }
    let lower = trimmed.to_ascii_lowercase();
    if !lower.starts_with("http://") && !lower.starts_with("https://") {
        return false;
    }
    for b in trimmed.bytes() {
        if b <= 0x20 || b == 0x7f || b == b'"' || b == b'`' || b == b'<' || b == b'>' {
            return false;
        }
    }
    let after_scheme = if lower.starts_with("https://") {
        &trimmed[8..]
    } else {
        &trimmed[7..]
    };
    let authority = after_scheme
        .split(['/', '?', '#'])
        .next()
        .unwrap_or("");
    if authority.is_empty() {
        return false;
    }
    let host_port = authority.rsplit('@').next().unwrap_or(authority);
    let host = host_port.split(':').next().unwrap_or("");
    if host_port.starts_with('[') {
        // IPv6 literal like [::1]:8080
        host_port.contains(']')
    } else {
        !host.is_empty()
    }
}

/// Detect installer format from a file path or URL (query/fragment ignored).
pub fn detect_installer(input: &str) -> &'static str {
    let s = input.trim();
    if s.is_empty() {
        return "unknown";
    }
    let no_query = s.split(['?', '#']).next().unwrap_or(s).to_ascii_lowercase();
    if no_query.ends_with(".msi") {
        "msi"
    } else if no_query.ends_with(".exe") {
        "exe"
    } else if no_query.ends_with(".zip") {
        "zip"
    } else if no_query.ends_with(".ps1") {
        "ps1"
    } else if no_query.ends_with(".msix") || no_query.ends_with(".appx") {
        "msix"
    } else if no_query.contains('.')
        && !no_query.contains('/')
        && !no_query.contains('\\')
        && !no_query.chars().any(|c| c.is_whitespace())
        && !matches!(
            no_query.rsplit('.').next().unwrap_or(""),
            "tar" | "gz" | "xz" | "bz2" | "7z" | "rar" | "md" | "txt" | "json" | "toml"
                | "yaml" | "yml" | "xml" | "csv" | "log" | "pdf" | "png" | "jpg" | "jpeg"
                | "gif" | "svg" | "html" | "css" | "js" | "ts" | "rs" | "cpp" | "hpp"
                | "c" | "h" | "py" | "sh" | "bat" | "cmd"
        )
    {
        "winget"
    } else {
        "unknown"
    }
}

/// Zip-Slip path traversal guard for archive extraction entries.
/// Returns true ONLY if `entry_path` is strictly relative and cannot escape the target dir.
pub fn is_safe_archive_path(entry_path: &str) -> bool {
    if entry_path.is_empty() || entry_path.contains('\0') {
        return false;
    }
    if entry_path.bytes().any(|b| b < 0x20) {
        return false;
    }
    // Reject absolute Unix/Windows paths, UNC paths, and leading whitespace
    if entry_path.starts_with('/')
        || entry_path.starts_with('\\')
        || entry_path.starts_with(char::is_whitespace)
    {
        return false;
    }
    // Reject Windows drive letter prefixes like "C:"
    let bytes = entry_path.as_bytes();
    if bytes.len() >= 2 && bytes[0].is_ascii_alphabetic() && bytes[1] == b':' {
        return false;
    }
    // Reject any ".." segment, ADS (':'), or reserved Windows device name
    for part in entry_path.split(['/', '\\']) {
        if part == ".." || part.contains(':') {
            return false;
        }
        let stem = part.split('.').next().unwrap_or(part).trim().to_ascii_uppercase();
        if matches!(
            stem.as_str(),
            "CON" | "PRN" | "AUX" | "NUL"
                | "COM1" | "COM2" | "COM3" | "COM4" | "COM5" | "COM6" | "COM7" | "COM8" | "COM9"
                | "LPT1" | "LPT2" | "LPT3" | "LPT4" | "LPT5" | "LPT6" | "LPT7" | "LPT8" | "LPT9"
        ) {
            return false;
        }
    }
    true
}

/// Sanitize an untrusted string into a safe Windows filename.
pub fn sanitize_filename(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for ch in input.chars() {
        let invalid = matches!(
            ch,
            '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*'
        ) || (ch as u32) < 0x20;
        if invalid {
            out.push('_');
        } else {
            out.push(ch);
        }
    }
    while out.ends_with(['.', ' ']) {
        out.pop();
    }
    if out.is_empty() {
        return "download".to_string();
    }
    let stem = out.split('.').next().unwrap_or(&out).to_ascii_uppercase();
    let is_reserved = matches!(
        stem.as_str(),
        "CON" | "PRN" | "AUX" | "NUL"
            | "COM1" | "COM2" | "COM3" | "COM4" | "COM5" | "COM6" | "COM7" | "COM8" | "COM9"
            | "LPT1" | "LPT2" | "LPT3" | "LPT4" | "LPT5" | "LPT6" | "LPT7" | "LPT8" | "LPT9"
    );
    if is_reserved {
        format!("_{}", out)
    } else {
        out
    }
}

/// Pure-Rust FIPS 180-4 SHA-256 implementation (zero external dependencies).
pub struct Sha256 {
    state: [u32; 8],
    bit_len: u64,
    buf: [u8; 64],
    buf_len: usize,
}

const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

impl Default for Sha256 {
    fn default() -> Self {
        Self::new()
    }
}

impl Sha256 {
    pub fn new() -> Self {
        Self {
            state: [
                0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
            ],
            bit_len: 0,
            buf: [0u8; 64],
            buf_len: 0,
        }
    }

    pub fn update(&mut self, data: &[u8]) {
        for &b in data {
            self.buf[self.buf_len] = b;
            self.buf_len += 1;
            if self.buf_len == 64 {
                self.compress();
                self.bit_len += 512;
                self.buf_len = 0;
            }
        }
    }

    pub fn finalize_hex(mut self) -> String {
        let mut i = self.buf_len;
        self.bit_len += (self.buf_len as u64) * 8;
        self.buf[i] = 0x80;
        i += 1;
        if i > 56 {
            while i < 64 {
                self.buf[i] = 0;
                i += 1;
            }
            self.compress();
            i = 0;
        }
        while i < 56 {
            self.buf[i] = 0;
            i += 1;
        }
        let len_bytes = self.bit_len.to_be_bytes();
        self.buf[56..64].copy_from_slice(&len_bytes);
        self.compress();

        let mut hex = String::with_capacity(64);
        for word in self.state {
            use std::fmt::Write;
            let _ = write!(&mut hex, "{:08x}", word);
        }
        hex
    }

    fn compress(&mut self) {
        let mut w = [0u32; 64];
        for (i, chunk) in self.buf.chunks_exact(4).enumerate() {
            w[i] = u32::from_be_bytes([chunk[0], chunk[1], chunk[2], chunk[3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }

        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = self.state;
        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let t1 = h.wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let t2 = s0.wrapping_add(maj);

            h = g;
            g = f;
            f = e;
            e = d.wrapping_add(t1);
            d = c;
            c = b;
            b = a;
            a = t1.wrapping_add(t2);
        }

        self.state[0] = self.state[0].wrapping_add(a);
        self.state[1] = self.state[1].wrapping_add(b);
        self.state[2] = self.state[2].wrapping_add(c);
        self.state[3] = self.state[3].wrapping_add(d);
        self.state[4] = self.state[4].wrapping_add(e);
        self.state[5] = self.state[5].wrapping_add(f);
        self.state[6] = self.state[6].wrapping_add(g);
        self.state[7] = self.state[7].wrapping_add(h);
    }
}

pub fn sha256_bytes(data: &[u8]) -> String {
    let mut h = Sha256::new();
    h.update(data);
    h.finalize_hex()
}

pub fn sha256_file(path: &Path) -> std::io::Result<String> {
    let mut file = File::open(path)?;
    let mut hasher = Sha256::new();
    let mut buf = [0u8; 64 * 1024];
    loop {
        let n = file.read(&mut buf)?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(hasher.finalize_hex())
}
