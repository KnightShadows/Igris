#pragma once

#include "index.hpp"

#include <string>

namespace scout {

struct TuiOptions {
    std::string source_label;
    std::size_t max_results = 50;
    QueryMode initial_mode = QueryMode::And;
};

// Launch the interactive full-screen terminal UI over an already-loaded index.
// Returns 0 on normal exit.
int run_tui(const InvertedIndex& index, const TuiOptions& opts = {});

} // namespace scout
