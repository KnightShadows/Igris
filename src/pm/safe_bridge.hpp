#pragma once

#include <string>

namespace igris::safe {

// True when the Rust memory-safe core DLL (igris_safe.dll) is loaded.
bool is_available();

// Strict URL validator backed by Rust (#![forbid(unsafe_code)]).
bool validate_url(const std::string& url);

// Detect installer type ("msi", "exe", "zip", "ps1", "msix", "winget", "unknown").
std::string detect_installer(const std::string& input);

// Zip-Slip path traversal guard for archive extraction entries.
bool is_safe_archive_path(const std::string& entry_path);

// Sanitize an untrusted string into a safe Windows filename.
std::string sanitize_filename(const std::string& input);

// Compute lowercase hex SHA-256 of a file using pure memory-safe Rust.
bool sha256_file(const std::string& path, std::string& out_hex);

} // namespace igris::safe
