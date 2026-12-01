// The analysis chain: segment, compat + NFC + case fold, optional accent stripping, stop words, stemming.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace cc {

struct Token {
  std::string term;
  uint32_t pos, begin, end;  // position and byte offsets
};

struct AnalyzerConfig {
  enum Stem { None, PorterStem, SStem } stem = PorterStem;
  bool stop = false;      // drop stop words (their positions stay counted)
  bool accents = true;    // keep accents; false strips combining marks
};

class Analyzer {
 public:
  explicit Analyzer(AnalyzerConfig c = {}) : cfg_(c) {}
  std::vector<Token> analyze(std::string_view text) const;
  std::string normalize(std::string_view word) const;  // fold without stemming: for wildcards and keyword input
  const AnalyzerConfig& config() const { return cfg_; }

 private:
  AnalyzerConfig cfg_;
};

bool is_stop_word(std::string_view w);
std::vector<std::string> char_ngrams(std::string_view s, size_t n);  // code point n-grams
std::vector<std::string> word_ngrams(const std::vector<std::string>& words, size_t n);

// Synonym groups: every member expands to the whole group at query time.
class Synonyms {
 public:
  void add_group(const std::vector<std::string>& g);
  std::vector<std::string> expand(const std::string& t) const;  // sorted, always contains t
 private:
  std::map<std::string, std::set<std::string>> m_;
};

// Splits a compound into dictionary words (Koehn and Knight: best geometric mean of part counts, with an optional
// linking "s"/"es" between parts). Returns {word} when no split beats the whole.
std::vector<std::string> split_compound(const std::string& w, const std::map<std::string, double>& counts, size_t min_part = 3);

// Naive Bayes over character trigrams with additive smoothing, trained on short original texts.
struct LangGuess { std::string lang; double posterior; };
std::vector<LangGuess> identify_language(std::string_view text);

}  // namespace cc
