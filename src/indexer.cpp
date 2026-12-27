#include "indexer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace scout {

namespace fs = std::filesystem;

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool should_skip_dir(const fs::path& p) {
    const std::string name = to_lower(p.filename().string());
    return name == ".git" || name == "build" || name == "node_modules" ||
           name == ".cache" || name == ".beru" || name == "dist" || name == "target";
}

bool is_likely_binary(const std::string& content) {
    const std::size_t sample = std::min<std::size_t>(content.size(), 4096);
    for (std::size_t i = 0; i < sample; ++i) {
        if (content[i] == '\0') {
            return true;
        }
    }
    return false;
}

std::string derive_title(const fs::path& p, const std::string& content) {
    std::istringstream iss(content);
    std::string line;
    int checked = 0;
    while (std::getline(iss, line) && checked < 5) {
        ++checked;
        const std::size_t first = line.find_first_not_of(" \t\r#");
        if (first != std::string::npos) {
            std::string trimmed = line.substr(first);
            while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == ' ' || trimmed.back() == '\t')) {
                trimmed.pop_back();
            }
            if (!trimmed.empty() && line.front() == '#') {
                return trimmed.substr(0, std::min<std::size_t>(trimmed.size(), 80));
            }
        }
    }
    return p.filename().string();
}

std::string highlight_line(const std::string& line, const std::vector<std::string>& terms) {
    if (terms.empty()) {
        return line;
    }
    constexpr const char* kHighlightStart = "\x1b[1;33m";
    constexpr const char* kHighlightEnd = "\x1b[0m";

    std::string out;
    out.reserve(line.size() + 32);
    std::size_t i = 0;
    const std::size_t n = line.size();

    while (i < n) {
        if (!std::isalnum(static_cast<unsigned char>(line[i])) && line[i] != '_') {
            out.push_back(line[i]);
            ++i;
            continue;
        }
        const std::size_t start = i;
        while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_')) {
            ++i;
        }
        std::string word = line.substr(start, i - start);
        std::string lower = to_lower(word);
        bool match = false;
        for (const auto& t : terms) {
            if (lower == t) {
                match = true;
                break;
            }
        }
        if (match) {
            out += kHighlightStart;
            out += word;
            out += kHighlightEnd;
        } else {
            out += word;
        }
    }
    return out;
}

} // namespace

IndexBuildSummary index_directory(InvertedIndex& index,
                                  const std::string& root_path,
                                  const IndexBuildOptions& opts) {
    const auto start = std::chrono::steady_clock::now();
    IndexBuildSummary summary;

    const fs::path root(root_path);
    if (!fs::exists(root)) {
        return summary;
    }

    auto process_file = [&](const fs::path& file_path) {
        std::error_code ec;
        const auto size = fs::file_size(file_path, ec);
        if (ec || size == 0 || size > opts.max_file_bytes) {
            ++summary.files_skipped;
            return;
        }

        if (!opts.extensions.empty()) {
            const std::string ext = to_lower(file_path.extension().string());
            if (!opts.extensions.contains(ext)) {
                ++summary.files_skipped;
                return;
            }
        }

        std::ifstream in(file_path, std::ios::binary);
        if (!in) {
            ++summary.files_skipped;
            return;
        }
        std::string content(static_cast<std::size_t>(size), '\0');
        in.read(content.data(), static_cast<std::streamsize>(size));

        if (is_likely_binary(content)) {
            ++summary.files_skipped;
            return;
        }

        const std::string path_str = file_path.lexically_normal().string();
        const std::string title = derive_title(file_path, content);
        index.add_document(path_str, title, content, size);
        ++summary.files_indexed;
    };

    if (fs::is_regular_file(root)) {
        process_file(root);
    } else if (fs::is_directory(root)) {
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            const auto& entry = *it;
            if (entry.is_directory(ec)) {
                if (should_skip_dir(entry.path())) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (entry.is_regular_file(ec)) {
                process_file(entry.path());
            }
        }
    }

    const auto end = std::chrono::steady_clock::now();
    summary.elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();
    return summary;
}

Snippet extract_snippet(const std::string& file_path,
                        const std::vector<std::string>& terms,
                        bool color,
                        std::size_t max_chars) {
    std::ifstream in(file_path);
    if (!in) {
        return {};
    }

    std::string line;
    std::size_t line_no = 0;
    std::size_t best_line_no = 0;
    std::size_t best_score = 0;
    std::string best_line;
    std::string first_nonempty;
    std::size_t first_nonempty_no = 0;

    while (std::getline(in, line)) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) {
            continue;
        }
        std::string trimmed = line.substr(first);
        if (first_nonempty.empty()) {
            first_nonempty = trimmed;
            first_nonempty_no = line_no;
        }

        const std::string lower = to_lower(trimmed);
        std::size_t score = 0;
        for (const auto& t : terms) {
            if (lower.find(t) != std::string::npos) {
                ++score;
            }
        }
        if (score > best_score) {
            best_score = score;
            best_line = std::move(trimmed);
            best_line_no = line_no;
        }
    }

    if (best_line.empty()) {
        best_line = std::move(first_nonempty);
        best_line_no = first_nonempty_no;
    }

    if (best_line.size() > max_chars) {
        best_line.resize(max_chars - 3);
        best_line += "...";
    }

    if (color) {
        best_line = highlight_line(best_line, terms);
    }

    return Snippet{best_line_no, std::move(best_line)};
}

} // namespace scout
