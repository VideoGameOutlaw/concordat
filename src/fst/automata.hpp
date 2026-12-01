// Levenshtein and regular-expression automata over code points, both determinised lazily.
#pragma once
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "fst/fst.hpp"

namespace cc {

// Accepts strings within k edits of the pattern (k <= 3). With transpositions the distance is optimal string
// alignment. A state is the clipped dynamic-programming row (and, with transpositions, the previous row and letter).
class LevAutomaton : public Automaton {
 public:
  LevAutomaton(std::u32string pattern, int k, bool transpositions = false, size_t exact_prefix = 0);
  int start() override { return 0; }
  int step(int state, char32_t c) override;
  bool accept(int state) override { return row_[size_t(state)][n_] <= k_ && row_[size_t(state)].back() == fixed_; }
  int distance(int state) const { return row_[size_t(state)][n_]; }
  size_t states() const { return row_.size(); }

 private:
  int intern(std::vector<uint8_t> row);
  std::u32string p_;
  size_t n_;
  int k_;
  bool tr_;
  size_t fixed_;
  std::vector<std::vector<uint8_t>> row_;
  std::map<std::vector<uint8_t>, int> ids_;
  std::vector<std::map<uint32_t, int>> next_;
  std::u32string alpha_;
};

int levenshtein(const std::u32string& a, const std::u32string& b);
int osa_distance(const std::u32string& a, const std::u32string& b);

struct RegexError : std::runtime_error {
  size_t pos;
  RegexError(const std::string& m, size_t p) : std::runtime_error(m), pos(p) {}
};

struct RegexNode {
  enum Op { Empty, Char, Cat, Alt, Star } op = Empty;
  std::vector<std::pair<char32_t, char32_t>> set;  // Char: sorted disjoint ranges
  std::vector<std::shared_ptr<RegexNode>> kids;
};
using RegexTree = std::shared_ptr<RegexNode>;

// Syntax: literals, ., [abc] [^a-z], \d \w \s \. and other escapes, ( ) | * + ? {m} {m,} {m,n}. The tree is a pure
// regular expression: counted repeats are unrolled (at most 64 copies).
RegexTree parse_regex(std::string_view s);
RegexTree regex_literal(std::u32string_view s);
// Wildcard pattern (* any run, ? one character, \ escapes) as a tree.
RegexTree wildcard_tree(std::string_view s);
RegexTree regex_cat(std::vector<RegexTree> k);
RegexTree regex_any_star();
bool regex_oracle(const RegexTree& t, const std::u32string& s);  // backtracking, for tests

class RegexAutomaton : public Automaton {
 public:
  explicit RegexAutomaton(const RegexTree& t);
  int start() override { return 0; }
  int step(int state, char32_t c) override;
  bool accept(int state) override { return accept_[size_t(state)]; }
  size_t states() const { return sets_.size(); }
  bool full_match(std::string_view s);

 private:
  struct Nfa { int out = -1, out1 = -1; const RegexNode* ch = nullptr; };
  struct Frag { int in, out; };
  Frag build(const RegexNode& n);
  void close(int s, std::set<int>& o) const;
  int intern(const std::set<int>& s);
  RegexTree keep_;
  std::vector<Nfa> nfa_;
  int final_ = 0;
  std::vector<std::vector<int>> sets_;
  std::vector<bool> accept_;
  std::map<std::vector<int>, int> ids_;
  std::vector<std::map<char32_t, int>> next_;
};

// What trigrams must a matching text contain? A monotone boolean formula over trigrams (code point triples as UTF-8).
struct GramQuery {
  enum Op { All, None, And, Or } op = All;
  std::set<std::string> grams;
  std::vector<GramQuery> kids;
  bool matches(const std::set<std::string>& have) const;
  std::string str() const;
};
GramQuery plan_trigrams(const RegexTree& t);

}  // namespace cc
