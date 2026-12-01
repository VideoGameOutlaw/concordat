// Highlighting, snippets, more-like-this, suggestion, spelling correction and percolation.
#pragma once
#include "query/search.hpp"

namespace cc {

struct Mark { uint32_t begin, end; };  // bytes
// Byte ranges in a document's field that the query matches. Phrases mark only positions that take part in a match.
std::vector<Mark> highlight(Searcher& s, const QPtr& q, uint32_t doc, const std::string& field);
// The window of the text with the most distinct marked words (then the most marks, then the earliest), on word
// boundaries, with marks wrapped.
std::string snippet(const std::string& text, const std::vector<Mark>& marks, size_t width, const std::string& open = "<b>", const std::string& close = "</b>");

// Terms of a document ranked by tf * idf, as a boosted disjunction that excludes the document itself.
QPtr more_like_this(Searcher& s, uint32_t doc, const std::string& field, size_t max_terms = 12, double min_df = 2);

// Completion dictionary: an FST whose outputs are costs (heaviest word costs zero), searched best-first.
class Suggester {
 public:
  explicit Suggester(const std::map<std::string, uint64_t>& weights);
  Suggester(Suggester&&) = default;  // the FST points into data_, which a move keeps in place
  Suggester(const Suggester&) = delete;
  static Suggester of_field(const Snapshot& s, const std::string& field);
  struct Item { std::string text; uint64_t weight; };
  std::vector<Item> complete(const std::string& prefix, size_t k, size_t* expanded = nullptr) const;
  // Noisy channel: prior from weights, likelihood from a weighted edit alignment (neighbouring keys, doubled letters and
  // swaps are cheap). Candidates come from a Levenshtein automaton intersected with the FST.
  std::vector<std::pair<std::string, double>> correct(const std::string& word, size_t k, int max_edits = 2) const;
  std::map<std::string, double> counts() const;
  const Fst& fst() const { return fst_; }

 private:
  Bytes data_;
  Fst fst_;
  uint64_t top_ = 0;
  double total_ = 0;
};
double edit_cost(const std::u32string& intended, const std::u32string& typed);

// Reverse search: which stored queries match this document? Queries are filed under a set of terms one of which must be
// present, so only candidates are run.
class Percolator {
 public:
  explicit Percolator(Config cfg);
  void add(const std::string& name, const std::string& query);
  std::vector<std::string> match(const Json& doc, size_t* candidates = nullptr) const;

 private:
  struct Entry { std::string name; QPtr q; };
  Config cfg_;
  std::vector<Entry> entries_;
  std::map<std::string, std::vector<size_t>> by_term_;
  std::vector<size_t> always_;
};

}  // namespace cc
