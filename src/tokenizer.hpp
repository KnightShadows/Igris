#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace scout {

struct Token {
    std::string text;
    std::uint32_t position = 0; // token ordinal in document
    std::size_t byte_offset = 0;
};

// Lowercase and split text into alphanumeric tokens (preserving underscores/apostrophes inside words).
// When remove_stopwords is true, common English stopwords are omitted from the output,
// while positions remain strictly monotonic with original token indices so phrase offsets stay accurate.
std::vector<Token> tokenize(std::string_view text, bool remove_stopwords = true);

// Normalize a single query word (lowercase, strip non-alnum edges).
std::string normalize_term(std::string_view raw);

bool is_stopword(std::string_view term);

} // namespace scout
