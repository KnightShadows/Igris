#include "tokenizer.hpp"

#include <cctype>
#include <unordered_set>

namespace scout {

namespace {

inline bool is_word_char(unsigned char c) {
    return std::isalnum(c) != 0 || c == '_';
}

const std::unordered_set<std::string_view>& stopwords() {
    static const std::unordered_set<std::string_view> kStopwords = {
        "a", "an", "and", "are", "as", "at", "be", "but", "by", "for",
        "from", "has", "have", "in", "into", "is", "it", "its", "of",
        "on", "or", "that", "the", "their", "there", "these", "this",
        "to", "was", "were", "will", "with", "would", "can", "could",
        "should", "may", "might", "do", "does", "did", "not", "no",
        "so", "if", "then", "than", "when", "where", "which", "who",
        "what", "how", "all", "any", "each", "more", "most", "other",
        "some", "such", "only", "own", "same", "too", "very", "just"
    };
    return kStopwords;
}

} // namespace

bool is_stopword(std::string_view term) {
    return stopwords().contains(term);
}

std::string normalize_term(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (is_word_char(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    return out;
}

std::vector<Token> tokenize(std::string_view text, bool remove_stopwords) {
    std::vector<Token> tokens;
    std::size_t i = 0;
    const std::size_t n = text.size();
    std::uint32_t pos = 0;

    while (i < n) {
        while (i < n && !is_word_char(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        const std::size_t start = i;
        while (i < n && is_word_char(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        std::string word;
        word.reserve(i - start);
        for (std::size_t j = start; j < i; ++j) {
            word.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(text[j]))));
        }

        if (!remove_stopwords || !is_stopword(word)) {
            tokens.push_back(Token{std::move(word), pos, start});
        }
        ++pos;
    }

    return tokens;
}

} // namespace scout
