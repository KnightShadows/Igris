#include "installer.hpp"
#include "db.hpp"
#include "process.hpp"
#include "safe_bridge.hpp"
#include "../net.hpp"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

std::string ps_quote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('\'');
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '\'') {
            out += "''";
        } else if (c == 0xE2 && i + 2 < s.size() &&
                   static_cast<unsigned char>(s[i + 1]) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) >= 0x98 &&
                    static_cast<unsigned char>(s[i + 2]) <= 0x9B)) {
            // Double Unicode curly single quotes (U+2018..U+201B), which PowerShell treats as delimiters.
            out.append(s, i, 3);
            out.append(s, i, 3);
            i += 2;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out.push_back('\'');
    return out;
}

std::string default_dir(const char* sub) {
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) {
        const auto p = std::filesystem::path(up) / ".igris" / sub;
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p.string();
    }
#endif
    std::error_code ec;
    std::filesystem::create_directories(sub, ec);
    return sub;
}

std::string filename_from_source(const std::string& src) {
    const auto q = src.find_first_of("?#");
    const std::string clean = (q == std::string::npos) ? src : src.substr(0, q);
    const auto slash = clean.find_last_of("/\\");
    const std::string base = (slash == std::string::npos) ? clean : clean.substr(slash + 1);
    return igris::safe::sanitize_filename(base.empty() ? "download.bin" : base);
}

bool download_to_file(const std::string& url, const std::string& out_path, std::string& out_err) {
    if (!igris::safe::validate_url(url)) {
        out_err = "Rejected unsafe URL: " + url;
        return false;
    }
    std::ofstream fout(out_path, std::ios::binary | std::ios::trunc);
    if (!fout) {
        out_err = "Failed to open output file: " + out_path;
        return false;
    }
    scout::HttpRequestOptions opts;
    opts.timeout_ms = 60000;
    opts.max_body_bytes = 256 * 1024 * 1024;
    opts.on_chunk = [&fout](const char* data, std::size_t n) -> bool {
        fout.write(data, static_cast<std::streamsize>(n));
        return !fout.fail();
    };
    const auto resp = scout::http_request(url, opts);
    fout.close();
    if (!resp.error.empty() || resp.status_code >= 400 || fout.fail()) {
        std::error_code ec;
        std::filesystem::remove(out_path, ec);
        out_err = !resp.error.empty()
                      ? resp.error
                      : (fout.fail() ? "Disk write failed" : ("HTTP " + std::to_string(resp.status_code)));
        return false;
    }
    return true;
}

} // namespace

bool hex_equals_ci(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

int cmd_install_file(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: igris install-file <path|url> [--sha256 <hex>] [--name <name>] [--dir <dest>] [--allow-script]\n";
        return 1;
    }

    InstallFileOptions opt;
    bool require_signed = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--sha256" && i + 1 < argc) opt.expected_sha256 = argv[++i];
        else if (a == "--name" && i + 1 < argc) opt.name = argv[++i];
        else if (a == "--dir" && i + 1 < argc) opt.dest_dir = argv[++i];
        else if (a == "--allow-script") opt.allow_script = true;
        else if (a == "--require-signed") require_signed = true;
        else if (opt.source.empty() && !a.empty() && a.front() != '-') opt.source = a;
        else {
            std::cerr << "Unknown option: " << a << "\n";
            return 1;
        }
    }
    if (opt.source.empty()) {
        std::cerr << "Error: missing file path or URL.\n";
        return 1;
    }

    std::string local_path = opt.source;
    const bool is_url = (opt.source.rfind("http://", 0) == 0 || opt.source.rfind("https://", 0) == 0);
    if (is_url) {
        const std::string dl_dir = default_dir("downloads");
        local_path = (std::filesystem::path(dl_dir) / filename_from_source(opt.source)).string();
        std::cout << "Downloading " << opt.source << "...\n";
        std::string dl_err;
        if (!download_to_file(opt.source, local_path, dl_err)) {
            std::cerr << "  [FAIL] " << dl_err << "\n";
            return 1;
        }
        std::cout << "  [OK] Saved to " << local_path << "\n";
    }

    if (!std::filesystem::exists(local_path)) {
        std::cerr << "Error: file not found: " << local_path << "\n";
        return 1;
    }

    const std::string kind = igris::safe::detect_installer(local_path);
    std::cout << "Detected installer format: " << kind << "\n";

    // Optional / recommended SHA-256 verification via pure Rust igris_safe.dll
    std::string actual_hash;
    if (igris::safe::sha256_file(local_path, actual_hash)) {
        std::cout << "  SHA-256: " << actual_hash << "\n";
        if (!opt.expected_sha256.empty() && !hex_equals_ci(actual_hash, opt.expected_sha256)) {
            std::cerr << "  [FAIL] SHA-256 mismatch! Expected: " << opt.expected_sha256 << "\n";
            return 2;
        }
        if (!opt.expected_sha256.empty()) {
            std::cout << "  [OK] SHA-256 verified via igris-safe\n";
        }
    } else if (!opt.expected_sha256.empty()) {
        std::cerr << "  [FAIL] Could not verify SHA-256 (igris_safe.dll unavailable).\n";
        return 2;
    }

#ifdef _WIN32
    // Authenticode digital signature check for executable installers (.exe / .msi)
    if (kind == "exe" || kind == "msi") {
        const auto sig = run_process(
            "powershell",
            {"-NoProfile", "-Command",
             "$s = Get-AuthenticodeSignature -LiteralPath " + ps_quote(local_path) + "; "
             "Write-Output ($s.Status.ToString() + '|' + $s.SignerCertificate.Subject)"},
            15000);
        if (sig.launched && sig.exit_code == 0) {
            std::string line = strip_ansi(sig.stdout_text);
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
            const bool is_valid = (line.rfind("Valid|", 0) == 0);
            if (is_valid) {
                std::cout << "  [OK] Authenticode signature: " << line << "\n";
            } else {
                std::cout << "  [WARN] Authenticode signature: " << (line.empty() ? "Unknown" : line) << "\n";
                if (require_signed) {
                    std::cerr << "  [BLOCKED] --require-signed rejected unsigned/invalid installer.\n";
                    return 5;
                }
            }
        }
    }
#endif

    const std::string pkg_name = opt.name.empty()
        ? igris::safe::sanitize_filename(std::filesystem::path(local_path).stem().string())
        : opt.name;

    PackageDB db;
    ProcessResult pr;
    std::string install_loc = local_path;

    if (kind == "msi") {
        pr = run_process("msiexec.exe", {"/i", local_path, "/passive", "/norestart"}, 300000);
    } else if (kind == "exe") {
        pr = run_process(local_path, {}, 300000);
    } else if (kind == "zip") {
        const std::string dest = opt.dest_dir.empty()
            ? (std::filesystem::path(default_dir("apps")) / pkg_name).string()
            : opt.dest_dir;
        install_loc = dest;
        // Validate all archive entry names through Rust Zip-Slip guard before extracting (fail-closed).
        const auto list_pr = run_process(
            "powershell",
            {"-NoProfile", "-Command",
             "Add-Type -AssemblyName System.IO.Compression.FileSystem; "
             "[System.IO.Compression.ZipFile]::OpenRead(" + ps_quote(local_path) + ").Entries | ForEach-Object { $_.FullName }"},
            30000);
        if (!list_pr.launched || list_pr.exit_code != 0) {
            std::cerr << "  [FAIL] Could not inspect archive entries before extraction (fail-closed).\n";
            if (!list_pr.stderr_text.empty()) std::cerr << "  " << strip_ansi(list_pr.stderr_text) << "\n";
            return 3;
        }
        {
            std::size_t pos = 0;
            const std::string clean = strip_ansi(list_pr.stdout_text);
            while (pos < clean.size()) {
                const auto nl = clean.find('\n', pos);
                std::string entry = (nl == std::string::npos) ? clean.substr(pos) : clean.substr(pos, nl - pos);
                while (!entry.empty() && (entry.back() == '\r' || entry.back() == ' ')) entry.pop_back();
                if (!entry.empty() && !igris::safe::is_safe_archive_path(entry)) {
                    std::cerr << "  [FAIL] Unsafe archive path blocked (Zip-Slip): " << entry << "\n";
                    return 3;
                }
                if (nl == std::string::npos) break;
                pos = nl + 1;
            }
        }
        std::error_code ec;
        std::filesystem::create_directories(dest, ec);
        pr = run_process(
            "powershell",
            {"-NoProfile", "-Command",
             "Expand-Archive -LiteralPath " + ps_quote(local_path) + " -DestinationPath " + ps_quote(dest) + " -Force"},
            120000);
    } else if (kind == "ps1") {
        if (!opt.allow_script) {
            std::cerr << "  [BLOCKED] Refusing to execute PowerShell script without --allow-script flag.\n";
            return 4;
        }
        pr = run_process(
            "powershell",
            {"-NoProfile", "-ExecutionPolicy", "Bypass", "-File", local_path},
            300000);
    } else {
        std::cerr << "  [FAIL] Unsupported installer format: " << kind << "\n";
        return 1;
    }

    db.record_history(pkg_name, "install-file:" + kind, pr.exit_code,
                      strip_ansi(pr.stdout_text), strip_ansi(pr.stderr_text));
    if (!pr.launched || pr.exit_code != 0) {
        std::cerr << "  [FAIL] Installation failed (exit " << pr.exit_code << ")\n";
        if (!pr.error.empty()) std::cerr << "  " << pr.error << "\n";
        return 1;
    }

    std::error_code abs_ec;
    const auto abs_loc = std::filesystem::absolute(install_loc, abs_ec);
    const std::string final_loc = abs_ec ? install_loc : abs_loc.string();

    PackageRecord rec;
    rec.name = pkg_name;
    rec.winget_id = "local:" + pkg_name;
    rec.source = is_url ? "url" : "local";
    rec.install_location = final_loc;
    rec.install_method = kind;
    rec.status = "installed";
    db.upsert_package(rec);

    std::cout << "  [OK] Installed " << pkg_name << " (" << kind << ") -> " << final_loc << "\n";
    return 0;
}

} // namespace igris::pm
