#include "index.hpp"
#include "tokenizer.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <unordered_set>

namespace scout {

namespace {

constexpr char kMagic[8] = {'S', 'C', 'O', 'U', 'T', 'I', 'D', 'X'};
constexpr std::uint32_t kFormatVersion = 1;

template <typename T>
void write_pod(std::ostream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
void read_pod(std::istream& in, T& value) {
    if (!in.read(reinterpret_cast<char*>(&value), sizeof(T))) {
        throw std::runtime_error("Corrupt or truncated index file");
    }
}

void write_string(std::ostream& out, const std::string& s) {
    const std::uint32_t len = static_cast<std::uint32_t>(s.size());
    write_pod(out, len);
    if (len > 0) {
        out.write(s.data(), len);
    }
}

std::string read_string(std::istream& in) {
    std::uint32_t len = 0;
    read_pod(in, len);
    std::string s(len, '\0');
    if (len > 0 && !in.read(s.data(), len)) {
        throw std::runtime_error("Corrupt or truncated string in index file");
    }
    return s;
}

const std::vector<std::uint32_t>* find_positions(const std::unordered_map<std::string, std::vector<Posting>>& postings,
                                                 const std::string& term,
                                                 std::uint32_t doc_id) {
    auto it = postings.find(term);
    if (it == postings.end()) {
        return nullptr;
    }
    const auto& list = it->second;
    auto pit = std::lower_bound(list.begin(), list.end(), doc_id,
                                [](const Posting& p, std::uint32_t id) { return p.doc_id < id; });
    if (pit != list.end() && pit->doc_id == doc_id) {
        return &pit->positions;
    }
    return nullptr;
}

} // namespace

std::uint32_t InvertedIndex::add_document(std::string path,
                                          std::string title,
                                          std::string_view content,
                                          std::uint64_t byte_size) {
    const std::uint32_t doc_id = static_cast<std::uint32_t>(docs_.size());
    auto tokens = tokenize(content, true);

    std::unordered_map<std::string, std::vector<std::uint32_t>> local_positions;
    local_positions.reserve(tokens.size());
    for (const auto& tok : tokens) {
        local_positions[tok.text].push_back(tok.position);
    }

    for (auto& [term, positions] : local_positions) {
        auto [it, inserted] = postings_.try_emplace(term);
        if (inserted) {
            terms_sorted_dirty_ = true;
        }
        it->second.push_back(Posting{doc_id, std::move(positions)});
    }

    const std::uint32_t doc_len = static_cast<std::uint32_t>(tokens.size());
    docs_.push_back(DocumentInfo{std::move(path), std::move(title), doc_len, byte_size});
    total_tokens_ += doc_len;
    total_bytes_ += byte_size;
    avg_doc_len_ = docs_.empty() ? 0.0 : static_cast<double>(total_tokens_) / static_cast<double>(docs_.size());
    return doc_id;
}

InvertedIndex::ParsedQuery InvertedIndex::parse_query(std::string_view query) {
    ParsedQuery pq;
    std::size_t i = 0;
    const std::size_t n = query.size();

    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(query[i]))) {
            ++i;
        }
        if (i >= n) {
            break;
        }

        // Exact phrase in quotes
        if (query[i] == '"') {
            ++i;
            const std::size_t start = i;
            while (i < n && query[i] != '"') {
                ++i;
            }
            const std::string_view raw_phrase = query.substr(start, i - start);
            if (i < n && query[i] == '"') {
                ++i;
            }
            auto phrase_tokens = tokenize(raw_phrase, true);
            if (!phrase_tokens.empty()) {
                const std::uint32_t base = phrase_tokens.front().position;
                std::vector<std::pair<std::string, std::uint32_t>> entry;
                entry.reserve(phrase_tokens.size());
                for (auto& tok : phrase_tokens) {
                    entry.emplace_back(std::move(tok.text), tok.position - base);
                }
                pq.phrases.push_back(std::move(entry));
            }
            continue;
        }

        const std::size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(query[i]))) {
            ++i;
        }
        std::string_view raw = query.substr(start, i - start);

        if (raw == "|" || raw == "OR" || raw == "or") {
            pq.force_or = true;
            continue;
        }

        if (raw.size() > 1 && raw[0] == '-') {
            std::string neg = normalize_term(raw.substr(1));
            if (!neg.empty()) {
                pq.excluded_terms.push_back(std::move(neg));
            }
            continue;
        }

        if (raw.size() > 1 && raw.back() == '*') {
            std::string pref = normalize_term(raw.substr(0, raw.size() - 1));
            if (!pref.empty()) {
                pq.prefixes.push_back(std::move(pref));
            }
            continue;
        }

        auto toks = tokenize(raw, true);
        for (auto& t : toks) {
            pq.terms.push_back(std::move(t.text));
        }
    }

    return pq;
}

double InvertedIndex::idf(std::size_t doc_freq) const {
    const double n = static_cast<double>(docs_.size());
    const double df = static_cast<double>(doc_freq);
    return std::log(1.0 + (n - df + 0.5) / (df + 0.5));
}

double InvertedIndex::bm25_score(std::size_t term_freq,
                                 std::size_t doc_len,
                                 std::size_t doc_freq,
                                 double k1,
                                 double b) const {
    if (docs_.empty() || doc_freq == 0 || term_freq == 0) {
        return 0.0;
    }
    const double tf = static_cast<double>(term_freq);
    const double dl = static_cast<double>(doc_len);
    const double avgdl = avg_doc_len_ > 0.0 ? avg_doc_len_ : 1.0;
    const double denom = tf + k1 * (1.0 - b + b * (dl / avgdl));
    return idf(doc_freq) * ((tf * (k1 + 1.0)) / denom);
}

bool InvertedIndex::matches_phrase(const std::vector<std::pair<std::string, std::uint32_t>>& phrase,
                                   std::uint32_t doc_id) const {
    if (phrase.empty()) {
        return false;
    }
    const auto* first_positions = find_positions(postings_, phrase[0].first, doc_id);
    if (!first_positions) {
        return false;
    }
    if (phrase.size() == 1) {
        return true;
    }

    for (std::uint32_t base_pos : *first_positions) {
        bool all_match = true;
        for (std::size_t idx = 1; idx < phrase.size(); ++idx) {
            const auto* next_positions = find_positions(postings_, phrase[idx].first, doc_id);
            if (!next_positions) {
                return false;
            }
            const std::uint32_t target = base_pos + phrase[idx].second;
            if (!std::binary_search(next_positions->begin(), next_positions->end(), target)) {
                all_match = false;
                break;
            }
        }
        if (all_match) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> InvertedIndex::expand_prefix(std::string_view prefix) const {
    if (terms_sorted_dirty_) {
        sorted_terms_.clear();
        sorted_terms_.reserve(postings_.size());
        for (const auto& [term, _] : postings_) {
            sorted_terms_.push_back(term);
        }
        std::sort(sorted_terms_.begin(), sorted_terms_.end());
        terms_sorted_dirty_ = false;
    }

    std::vector<std::string> expanded;
    const std::string pref_str(prefix);
    auto it = std::lower_bound(sorted_terms_.begin(), sorted_terms_.end(), pref_str);
    for (; it != sorted_terms_.end(); ++it) {
        if (it->size() < prefix.size() || it->compare(0, prefix.size(), prefix) != 0) {
            break;
        }
        expanded.push_back(*it);
    }
    return expanded;
}

std::vector<SearchResult> InvertedIndex::search(std::string_view query, const SearchOptions& opts) const {
    if (docs_.empty()) {
        return {};
    }

    const ParsedQuery pq = parse_query(query);
    const bool use_or = pq.force_or || opts.mode == QueryMode::Or;

    // Build excluded doc set
    std::unordered_set<std::uint32_t> excluded_docs;
    for (const auto& neg : pq.excluded_terms) {
        auto it = postings_.find(neg);
        if (it != postings_.end()) {
            for (const auto& p : it->second) {
                excluded_docs.insert(p.doc_id);
            }
        }
    }

    struct Clause {
        std::vector<std::string> terms;
        bool is_phrase = false;
        std::size_t phrase_index = 0;
    };

    std::vector<Clause> clauses;
    for (const auto& t : pq.terms) {
        clauses.push_back(Clause{{t}, false, 0});
    }
    for (const auto& pref : pq.prefixes) {
        auto expanded = expand_prefix(pref);
        clauses.push_back(Clause{std::move(expanded), false, 0});
    }
    for (std::size_t idx = 0; idx < pq.phrases.size(); ++idx) {
        std::vector<std::string> pterms;
        pterms.reserve(pq.phrases[idx].size());
        for (const auto& [t, _] : pq.phrases[idx]) {
            pterms.push_back(t);
        }
        clauses.push_back(Clause{std::move(pterms), true, idx});
    }

    if (clauses.empty()) {
        return {};
    }

    std::unordered_map<std::uint32_t, double> scores;
    std::unordered_map<std::uint32_t, std::size_t> clause_hits;
    std::unordered_map<std::uint32_t, std::unordered_set<std::string>> doc_terms;

    for (const auto& clause : clauses) {
        if (clause.terms.empty()) {
            continue;
        }
        if (clause.is_phrase) {
            const auto& phrase = pq.phrases[clause.phrase_index];
            auto first_it = postings_.find(phrase[0].first);
            if (first_it == postings_.end()) {
                continue;
            }
            for (const auto& posting : first_it->second) {
                if (excluded_docs.contains(posting.doc_id)) {
                    continue;
                }
                if (matches_phrase(phrase, posting.doc_id)) {
                    clause_hits[posting.doc_id] += 1;
                    double phrase_bonus = 0.0;
                    for (const auto& [pt, _] : phrase) {
                        auto pit = postings_.find(pt);
                        if (pit != postings_.end()) {
                            const auto* pos = find_positions(postings_, pt, posting.doc_id);
                            if (pos) {
                                phrase_bonus += bm25_score(pos->size(), docs_[posting.doc_id].length,
                                                           pit->second.size(), opts.bm25_k1, opts.bm25_b);
                            }
                        }
                        doc_terms[posting.doc_id].insert(pt);
                    }
                    // Give exact phrases a strong relevance boost
                    scores[posting.doc_id] += phrase_bonus * 1.5;
                }
            }
        } else {
            // Single term or prefix expansion (OR within prefix clause)
            std::unordered_set<std::uint32_t> hit_in_clause;
            for (const auto& term : clause.terms) {
                auto it = postings_.find(term);
                if (it == postings_.end()) {
                    continue;
                }
                const std::size_t df = it->second.size();
                for (const auto& posting : it->second) {
                    if (excluded_docs.contains(posting.doc_id)) {
                        continue;
                    }
                    scores[posting.doc_id] += bm25_score(posting.positions.size(),
                                                         docs_[posting.doc_id].length,
                                                         df,
                                                         opts.bm25_k1,
                                                         opts.bm25_b);
                    doc_terms[posting.doc_id].insert(term);
                    hit_in_clause.insert(posting.doc_id);
                }
            }
            for (std::uint32_t id : hit_in_clause) {
                clause_hits[id] += 1;
            }
        }
    }

    const std::size_t required_hits = use_or ? 1 : clauses.size();
    std::vector<SearchResult> results;
    results.reserve(scores.size());

    for (const auto& [doc_id, score] : scores) {
        if (clause_hits[doc_id] < required_hits) {
            continue;
        }
        std::vector<std::string> matched(doc_terms[doc_id].begin(), doc_terms[doc_id].end());
        std::sort(matched.begin(), matched.end());
        results.push_back(SearchResult{
            doc_id,
            score,
            docs_[doc_id].path,
            docs_[doc_id].title,
            std::move(matched)
        });
    }

    std::sort(results.begin(), results.end(), [](const SearchResult& a, const SearchResult& b) {
        if (std::abs(a.score - b.score) > 1e-9) {
            return a.score > b.score;
        }
        return a.path < b.path;
    });

    if (results.size() > opts.limit) {
        results.resize(opts.limit);
    }
    return results;
}

IndexStats InvertedIndex::stats() const {
    return IndexStats{
        docs_.size(),
        postings_.size(),
        total_tokens_,
        total_bytes_,
        avg_doc_len_
    };
}

std::vector<std::pair<std::string, std::size_t>> InvertedIndex::top_terms(std::size_t limit) const {
    std::vector<std::pair<std::string, std::size_t>> items;
    items.reserve(postings_.size());
    for (const auto& [term, list] : postings_) {
        items.emplace_back(term, list.size());
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) {
            return a.second > b.second;
        }
        return a.first < b.first;
    });
    if (items.size() > limit) {
        items.resize(limit);
    }
    return items;
}

void InvertedIndex::save(const std::string& file_path) const {
    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("Failed to open index file for writing: " + file_path);
    }

    out.write(kMagic, sizeof(kMagic));
    write_pod(out, kFormatVersion);

    const std::uint32_t doc_count = static_cast<std::uint32_t>(docs_.size());
    write_pod(out, doc_count);
    for (const auto& doc : docs_) {
        write_string(out, doc.path);
        write_string(out, doc.title);
        write_pod(out, doc.length);
        write_pod(out, doc.byte_size);
    }

    const std::uint32_t term_count = static_cast<std::uint32_t>(postings_.size());
    write_pod(out, term_count);
    for (const auto& [term, list] : postings_) {
        write_string(out, term);
        const std::uint32_t post_count = static_cast<std::uint32_t>(list.size());
        write_pod(out, post_count);
        for (const auto& p : list) {
            write_pod(out, p.doc_id);
            const std::uint32_t pos_count = static_cast<std::uint32_t>(p.positions.size());
            write_pod(out, pos_count);
            for (std::uint32_t pos : p.positions) {
                write_pod(out, pos);
            }
        }
    }
}

InvertedIndex InvertedIndex::load(const std::string& file_path) {
    std::ifstream in(file_path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("Failed to open index file for reading: " + file_path);
    }

    char magic[sizeof(kMagic)]{};
    if (!in.read(magic, sizeof(magic)) || !std::equal(std::begin(magic), std::end(magic), std::begin(kMagic))) {
        throw std::runtime_error("Invalid index file header: " + file_path);
    }

    std::uint32_t version = 0;
    read_pod(in, version);
    if (version != kFormatVersion) {
        throw std::runtime_error("Unsupported index file version: " + std::to_string(version));
    }

    InvertedIndex idx;
    std::uint32_t doc_count = 0;
    read_pod(in, doc_count);
    idx.docs_.reserve(doc_count);
    for (std::uint32_t i = 0; i < doc_count; ++i) {
        DocumentInfo doc;
        doc.path = read_string(in);
        doc.title = read_string(in);
        read_pod(in, doc.length);
        read_pod(in, doc.byte_size);
        idx.total_tokens_ += doc.length;
        idx.total_bytes_ += doc.byte_size;
        idx.docs_.push_back(std::move(doc));
    }
    idx.avg_doc_len_ = idx.docs_.empty()
                           ? 0.0
                           : static_cast<double>(idx.total_tokens_) / static_cast<double>(idx.docs_.size());

    std::uint32_t term_count = 0;
    read_pod(in, term_count);
    idx.postings_.reserve(term_count);
    for (std::uint32_t i = 0; i < term_count; ++i) {
        std::string term = read_string(in);
        std::uint32_t post_count = 0;
        read_pod(in, post_count);
        std::vector<Posting> list;
        list.reserve(post_count);
        for (std::uint32_t j = 0; j < post_count; ++j) {
            Posting p;
            read_pod(in, p.doc_id);
            std::uint32_t pos_count = 0;
            read_pod(in, pos_count);
            p.positions.resize(pos_count);
            for (std::uint32_t k = 0; k < pos_count; ++k) {
                read_pod(in, p.positions[k]);
            }
            list.push_back(std::move(p));
        }
        idx.postings_.emplace(std::move(term), std::move(list));
    }
    idx.terms_sorted_dirty_ = true;

    return idx;
}

} // namespace scout
