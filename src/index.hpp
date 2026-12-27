#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scout {

struct Posting {
    std::uint32_t doc_id = 0;
    std::vector<std::uint32_t> positions;
};

struct DocumentInfo {
    std::string path;
    std::string title;
    std::uint32_t length = 0; // total non-stopword tokens
    std::uint64_t byte_size = 0;
};

struct SearchResult {
    std::uint32_t doc_id = 0;
    double score = 0.0;
    std::string path;
    std::string title;
    std::vector<std::string> matched_terms;
};

enum class QueryMode {
    And,
    Or
};

struct SearchOptions {
    std::size_t limit = 10;
    QueryMode mode = QueryMode::And;
    double bm25_k1 = 1.5;
    double bm25_b = 0.75;
};

struct IndexStats {
    std::size_t doc_count = 0;
    std::size_t unique_terms = 0;
    std::uint64_t total_tokens = 0;
    std::uint64_t total_bytes = 0;
    double avg_doc_length = 0.0;
};

class InvertedIndex {
public:
    std::uint32_t add_document(std::string path, std::string title, std::string_view content, std::uint64_t byte_size = 0);

    std::vector<SearchResult> search(std::string_view query, const SearchOptions& opts = {}) const;

    IndexStats stats() const;
    std::vector<std::pair<std::string, std::size_t>> top_terms(std::size_t limit = 15) const;

    const std::vector<DocumentInfo>& documents() const { return docs_; }

    // Binary persistence
    void save(const std::string& file_path) const;
    static InvertedIndex load(const std::string& file_path);

private:
    struct ParsedQuery {
        std::vector<std::string> terms;
        std::vector<std::string> prefixes;
        std::vector<std::vector<std::pair<std::string, std::uint32_t>>> phrases; // (term, relative offset)
        std::vector<std::string> excluded_terms;
        bool force_or = false;
    };

    static ParsedQuery parse_query(std::string_view query);
    double idf(std::size_t doc_freq) const;
    double bm25_score(std::size_t term_freq, std::size_t doc_len, std::size_t doc_freq, double k1, double b) const;
    bool matches_phrase(const std::vector<std::pair<std::string, std::uint32_t>>& phrase, std::uint32_t doc_id) const;
    std::vector<std::string> expand_prefix(std::string_view prefix) const;

    mutable bool terms_sorted_dirty_ = true;
    mutable std::vector<std::string> sorted_terms_;
    std::vector<DocumentInfo> docs_;
    std::unordered_map<std::string, std::vector<Posting>> postings_;
    std::uint64_t total_tokens_ = 0;
    std::uint64_t total_bytes_ = 0;
    double avg_doc_len_ = 0.0;
};

} // namespace scout
