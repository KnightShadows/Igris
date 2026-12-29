#include "profiles.hpp"
#include "db.hpp"
#include "process.hpp"
#include "winget.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

std::string json_esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out.push_back(c);
    }
    return out;
}

std::string profiles_dir() {
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) {
        const auto p = std::filesystem::path(up) / ".igris" / "profiles";
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p.string();
    }
#endif
    std::error_code ec;
    std::filesystem::create_directories("profiles", ec);
    return "profiles";
}

bool is_valid_profile_name(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    for (unsigned char c : name) {
        if (!std::isalnum(c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

std::filesystem::path profile_path(const std::string& name) {
    return std::filesystem::path(profiles_dir()) / (name + ".json");
}

bool load_profile(const std::string& name, ProfileRecord& out) {
    if (!is_valid_profile_name(name)) return false;
    std::ifstream in(profile_path(name));
    if (!in) return false;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parse_profile_json(text, out);
}

bool save_profile(const ProfileRecord& p) {
    if (!is_valid_profile_name(p.name)) return false;
    std::ofstream out(profile_path(p.name), std::ios::trunc);
    if (!out) return false;
    out << serialize_profile_json(p);
    return static_cast<bool>(out);
}

std::string unescape_json_str(const std::string& json, std::size_t& pos) {
    std::string out;
    if (pos >= json.size() || json[pos] != '"') return out;
    ++pos;
    while (pos < json.size()) {
        const char c = json[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < json.size()) {
            const char e = json[pos++];
            switch (e) {
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                default:   out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string extract_json_str(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    std::size_t search_from = 0;
    while (true) {
        auto pos = json.find(needle, search_from);
        if (pos == std::string::npos) return "";
        // Ensure key is followed by optional whitespace and ':'
        std::size_t after = pos + needle.size();
        while (after < json.size() && std::isspace(static_cast<unsigned char>(json[after]))) ++after;
        if (after >= json.size() || json[after] != ':') {
            search_from = pos + needle.size();
            continue;
        }
        ++after;
        while (after < json.size() && std::isspace(static_cast<unsigned char>(json[after]))) ++after;
        if (after >= json.size() || json[after] != '"') return "";
        return unescape_json_str(json, after);
    }
}

} // namespace

std::string serialize_profile_json(const ProfileRecord& p) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"name\": \"" << json_esc(p.name) << "\",\n"
        << "  \"description\": \"" << json_esc(p.description) << "\",\n"
        << "  \"packages\": [\n";
    for (std::size_t i = 0; i < p.packages.size(); ++i) {
        oss << "    \"" << json_esc(p.packages[i]) << "\"";
        if (i + 1 < p.packages.size()) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n}\n";
    return oss.str();
}

bool parse_profile_json(const std::string& json, ProfileRecord& out) {
    out = ProfileRecord{};
    out.name = extract_json_str(json, "name");
    out.description = extract_json_str(json, "description");
    if (out.name.empty()) return false;

    const auto key = json.find("\"packages\"");
    if (key != std::string::npos) {
        const auto open = json.find('[', key);
        const auto close = (open == std::string::npos) ? std::string::npos : json.find(']', open);
        if (open != std::string::npos && close != std::string::npos) {
            std::size_t i = open + 1;
            while (i < close) {
                const auto q1 = json.find('"', i);
                if (q1 == std::string::npos || q1 >= close) break;
                std::size_t pos = q1;
                const std::string pkg = unescape_json_str(json, pos);
                if (!pkg.empty()) out.packages.push_back(pkg);
                i = pos;
            }
        }
    }
    return true;
}

int cmd_profile(int argc, char** argv) {
    const std::string sub = (argc >= 3) ? argv[2] : "list";

    if (sub == "list") {
        std::error_code ec;
        int count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(profiles_dir(), ec)) {
            if (entry.path().extension() != ".json") continue;
            ProfileRecord p;
            if (load_profile(entry.path().stem().string(), p)) {
                std::cout << "  " << p.name << " (" << p.packages.size() << " packages)";
                if (!p.description.empty()) std::cout << "  -  " << p.description;
                std::cout << "\n";
                ++count;
            }
        }
        if (count == 0) std::cout << "No profiles created yet. Use: igris profile create <name>\n";
        return 0;
    }

    if (sub == "create" && argc >= 4) {
        ProfileRecord p;
        p.name = argv[3];
        if (!is_valid_profile_name(p.name)) {
            std::cerr << "Error: invalid profile name '" << p.name << "' (use only letters, digits, '-', '_', '.')\n";
            return 1;
        }
        if (argc >= 5) p.description = argv[4];
        if (!save_profile(p)) {
            std::cerr << "Error: failed to create profile '" << p.name << "'\n";
            return 1;
        }
        std::cout << "[OK] Created profile '" << p.name << "' (" << profile_path(p.name).string() << ")\n";
        return 0;
    }

    if (sub == "add" && argc >= 5) {
        ProfileRecord p;
        if (!load_profile(argv[3], p)) {
            std::cerr << "Error: profile not found: " << argv[3] << "\n";
            return 1;
        }
        const std::string pkg = argv[4];
        if (std::find(p.packages.begin(), p.packages.end(), pkg) == p.packages.end()) {
            p.packages.push_back(pkg);
            save_profile(p);
        }
        std::cout << "[OK] Added '" << pkg << "' to profile '" << p.name << "'\n";
        return 0;
    }

    if (sub == "remove" && argc >= 5) {
        ProfileRecord p;
        if (!load_profile(argv[3], p)) {
            std::cerr << "Error: profile not found: " << argv[3] << "\n";
            return 1;
        }
        const std::string pkg = argv[4];
        p.packages.erase(std::remove(p.packages.begin(), p.packages.end(), pkg), p.packages.end());
        save_profile(p);
        std::cout << "[OK] Removed '" << pkg << "' from profile '" << p.name << "'\n";
        return 0;
    }

    if (sub == "show" && argc >= 4) {
        ProfileRecord p;
        if (!load_profile(argv[3], p)) {
            std::cerr << "Error: profile not found: " << argv[3] << "\n";
            return 1;
        }
        std::cout << serialize_profile_json(p);
        return 0;
    }

    if (sub == "export" && argc >= 4) {
        ProfileRecord p;
        if (!load_profile(argv[3], p)) {
            std::cerr << "Error: profile not found: " << argv[3] << "\n";
            return 1;
        }
        const std::string out_file = (argc >= 5) ? argv[4] : (p.name + ".json");
        std::ofstream out(out_file, std::ios::trunc);
        if (!out) {
            std::cerr << "Error: cannot write " << out_file << "\n";
            return 1;
        }
        out << serialize_profile_json(p);
        std::cout << "[OK] Exported profile '" << p.name << "' -> " << out_file << "\n";
        return 0;
    }

    if (sub == "import" && argc >= 4) {
        std::ifstream in(argv[3]);
        if (!in) {
            std::cerr << "Error: cannot read " << argv[3] << "\n";
            return 1;
        }
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ProfileRecord p;
        if (!parse_profile_json(text, p) || !is_valid_profile_name(p.name)) {
            std::cerr << "Error: invalid profile JSON or name: " << argv[3] << "\n";
            return 1;
        }
        if (!save_profile(p)) {
            std::cerr << "Error: failed to save imported profile '" << p.name << "'\n";
            return 1;
        }
        std::cout << "[OK] Imported profile '" << p.name << "' (" << p.packages.size() << " packages)\n";
        return 0;
    }

    if (sub == "delete" && argc >= 4) {
        if (!is_valid_profile_name(argv[3])) {
            std::cerr << "Error: invalid profile name: " << argv[3] << "\n";
            return 1;
        }
        std::error_code ec;
        if (std::filesystem::remove(profile_path(argv[3]), ec)) {
            std::cout << "[OK] Deleted profile '" << argv[3] << "'\n";
            return 0;
        }
        std::cerr << "Error: profile not found: " << argv[3] << "\n";
        return 1;
    }

    if (sub == "install" && argc >= 4) {
        ProfileRecord p;
        if (!load_profile(argv[3], p)) {
            std::cerr << "Error: profile not found: " << argv[3] << "\n";
            return 1;
        }
        PackageDB db;
        int ok_count = 0;
        for (const auto& pkg : p.packages) {
            std::cout << "Installing " << pkg << "...\n";
            const auto pr = winget_install(pkg);
            db.record_history(pkg, "profile-install:" + p.name, pr.exit_code,
                              strip_ansi(pr.stdout_text), strip_ansi(pr.stderr_text));
            if (pr.launched && pr.exit_code == 0) {
                ++ok_count;
                std::cout << "  [OK] " << pkg << "\n";
            } else {
                std::cerr << "  [FAIL] " << pkg << " (exit " << pr.exit_code << ")\n";
            }
        }
        std::cout << "Profile '" << p.name << "': " << ok_count << "/" << p.packages.size() << " installed.\n";
        return (ok_count == static_cast<int>(p.packages.size())) ? 0 : 1;
    }

    std::cerr << "Usage: igris profile <list|create|add|remove|show|install|export|import|delete>\n";
    return 1;
}

} // namespace igris::pm
