pub mod guards;

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int};
use std::path::Path;

unsafe fn read_cstr<'a>(ptr: *const c_char) -> Option<&'a str> {
    if ptr.is_null() {
        return None;
    }
    CStr::from_ptr(ptr).to_str().ok()
}

unsafe fn write_cstr(value: &str, out_buf: *mut c_char, out_cap: usize) -> c_int {
    if out_buf.is_null() || out_cap == 0 {
        return 0;
    }
    let Ok(cstr) = CString::new(value) else {
        return 0;
    };
    let bytes = cstr.as_bytes_with_nul();
    if bytes.len() > out_cap {
        return 0;
    }
    std::ptr::copy_nonoverlapping(bytes.as_ptr() as *const c_char, out_buf, bytes.len());
    1
}

/// Returns 1 if `url` is a valid, safe http/https URL; 0 otherwise.
#[no_mangle]
pub extern "C" fn igris_safe_validate_url(url: *const c_char) -> c_int {
    let Some(s) = (unsafe { read_cstr(url) }) else {
        return 0;
    };
    if guards::validate_url(s) { 1 } else { 0 }
}

/// Writes installer kind ("msi", "exe", "zip", "ps1", "msix", "winget", "unknown") into `out_buf`.
#[no_mangle]
pub extern "C" fn igris_safe_detect_installer(
    input: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> c_int {
    let Some(s) = (unsafe { read_cstr(input) }) else {
        return 0;
    };
    let kind = guards::detect_installer(s);
    unsafe { write_cstr(kind, out_buf, out_cap) }
}

/// Returns 1 if an archive entry path cannot escape the extraction directory (Zip-Slip guard).
#[no_mangle]
pub extern "C" fn igris_safe_check_zip_path(entry_path: *const c_char) -> c_int {
    let Some(s) = (unsafe { read_cstr(entry_path) }) else {
        return 0;
    };
    if guards::is_safe_archive_path(s) { 1 } else { 0 }
}

/// Sanitizes an untrusted string into a safe Windows filename in `out_buf`.
#[no_mangle]
pub extern "C" fn igris_safe_sanitize_filename(
    input: *const c_char,
    out_buf: *mut c_char,
    out_cap: usize,
) -> c_int {
    let Some(s) = (unsafe { read_cstr(input) }) else {
        return 0;
    };
    let clean = guards::sanitize_filename(s);
    unsafe { write_cstr(&clean, out_buf, out_cap) }
}

/// Computes lowercase hex SHA-256 of `path` using pure memory-safe Rust (out_cap >= 65).
#[no_mangle]
pub extern "C" fn igris_safe_sha256_file(
    path: *const c_char,
    out_hex: *mut c_char,
    out_cap: usize,
) -> c_int {
    let Some(s) = (unsafe { read_cstr(path) }) else {
        return 0;
    };
    let Ok(hex) = guards::sha256_file(Path::new(s)) else {
        return 0;
    };
    unsafe { write_cstr(&hex, out_hex, out_cap) }
}

#[cfg(test)]
mod tests {
    use super::guards;

    #[test]
    fn test_validate_url() {
        assert!(guards::validate_url("https://example.com/app.exe"));
        assert!(guards::validate_url("http://localhost:8080/api"));
        assert!(!guards::validate_url("javascript:alert(1)"));
        assert!(!guards::validate_url("file:///C:/Windows/System32/cmd.exe"));
        assert!(!guards::validate_url("https://evil.com/\"`"));
        assert!(!guards::validate_url("https://evil.com/\r\nX-Injected: 1"));
    }

    #[test]
    fn test_detect_installer() {
        assert_eq!(guards::detect_installer("https://x.com/setup.msi?v=1"), "msi");
        assert_eq!(guards::detect_installer("C:\\temp\\app.EXE"), "exe");
        assert_eq!(guards::detect_installer("tool.zip"), "zip");
        assert_eq!(guards::detect_installer("install.ps1"), "ps1");
        assert_eq!(guards::detect_installer("Microsoft.VisualStudioCode"), "winget");
        assert_eq!(guards::detect_installer(""), "unknown");
    }

    #[test]
    fn test_zip_slip_guard() {
        assert!(guards::is_safe_archive_path("bin/igris.exe"));
        assert!(guards::is_safe_archive_path("docs/README.md"));
        assert!(!guards::is_safe_archive_path("../evil.exe"));
        assert!(!guards::is_safe_archive_path("foo/../../Windows/System32/a.dll"));
        assert!(!guards::is_safe_archive_path("C:\\Windows\\a.dll"));
        assert!(!guards::is_safe_archive_path("/etc/passwd"));
        assert!(!guards::is_safe_archive_path("\\\\server\\share\\a.exe"));
    }

    #[test]
    fn test_sanitize_filename() {
        assert_eq!(guards::sanitize_filename("my:app?.exe"), "my_app_.exe");
        assert_eq!(guards::sanitize_filename("CON.txt"), "_CON.txt");
        assert_eq!(guards::sanitize_filename("...  "), "download");
    }

    #[test]
    fn test_sha256_vectors() {
        assert_eq!(
            guards::sha256_bytes(b""),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        );
        assert_eq!(
            guards::sha256_bytes(b"abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
    }
}
