#pragma once

#include "index.hpp"

#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

namespace scout {

struct IndexBuildOptions {
    std::unordered_set<std::string> extensions; // lowercase with leading dot, e.g. ".md"; empty = all text files
    std::size_t max_file_bytes = 2 * 1024 * 1024;
};

struct IndexBuildSummary {
    std::size_t files_indexed = 0;
    std::size_t files_skipped = 0;
    double elapsed_ms = 0.0;
};

// Recursively index all text files under root_path into index.
IndexBuildSummary index_directory(InvertedIndex& index,
                                  const std::string& root_path,
                                  const IndexBuildOptions& opts = {});

// Extract a short matching snippet from a file on disk and optionally highlight matched terms with ANSI codes.
struct Snippet {
    std::size_t line_number = 0;
    std::string text;
};

Snippet extract_snippet(const std::string& file_path,
                        const std::vector<std::string>& terms,
                        bool color = true,
                        std::size_t max_chars = 160);

} // namespace scout
