#include <algorithm>
#include <map>
#include <set>

#include "check.hpp"
#include "core/rng.hpp"
#include "fst/automata.hpp"
#include "text/unicode.hpp"

using namespace cc;

namespace {
std::string word(Rng& r, int alpha, size_t max) {
  std::string s;
  for (size_t n = r.below(max + 1); n; n--) s += char('a' + r.below(uint64_t(alpha)));
  return s;
}
Bytes build(const std::map<std::string, uint64_t>& m, size_t* states = nullptr) {
  FstBuilder b;
  for (auto& [k, v] : m) b.add(k, v);
  ByteWriter w;
  b.finish(w);
  if (states) *states = b.states();
  return w.out;
}
// Minimal number of states, computed independently: push outputs to their earliest position in the trie (each state's
// residual function relative to its minimum), then count distinct residual functions.
std::string residual(const std::map<std::string, uint64_t>& m, std::set<std::string>& distinct) {
  std::string sig;
  std::map<char, std::map<std::string, uint64_t>> kids;
  for (auto& [k, v] : m) {
    if (k.empty()) sig += "F" + std::to_string(v) + ";";
    else kids[k[0]][k.substr(1)] = v;
  }
  for (auto& [c, sub] : kids) {
    uint64_t lo = UINT64_MAX;
    for (auto& [k, v] : sub) lo = std::min(lo, v);
    for (auto& [k, v] : sub) v -= lo;
    sig += std::string(1, c) + std::to_string(lo) + "(" + residual(sub, distinct) + ")";
  }
  distinct.insert(sig);
  return sig;
}
std::u32string u(const std::string& s) { return utf8_decode(s); }
}  // namespace

TEST(fst_against_map_and_minimal) {
  Rng r(1);
  for (int t = 0; t < 400; t++) {
    std::map<std::string, uint64_t> m;
    for (size_t n = r.below(60); n; n--) m[word(r, 2 + t % 3, 7)] = r.chance(0.5) ? r.below(5) : r.next() >> r.below(60);
    size_t states;
    Bytes b = build(m, &states);
    Fst f{Span(b)};
    for (auto& [k, v] : m) CHECK(f.get(k) == std::optional<uint64_t>(v));
    for (int k = 0; k < 40; k++) { auto w = word(r, 4, 8); CHECK(f.get(w).has_value() == (m.count(w) > 0)); }
    std::map<std::string, uint64_t> seen;
    f.each([&](const std::string& k, uint64_t v) { CHECK(seen.empty() || seen.rbegin()->first < k); seen[k] = v; return true; });
    CHECK(seen == m);
    std::string lo = word(r, 3, 4), hi = word(r, 3, 4);
    std::vector<std::string> got, want;
    f.each([&](const std::string& k, uint64_t) { got.push_back(k); return true; }, lo, hi);
    for (auto& [k, v] : m) if (k >= lo && (hi.empty() || k < hi)) want.push_back(k);
    CHECK(got == want);
    if (!m.empty()) {
      uint64_t mn = UINT64_MAX;
      for (auto& [k, v] : m) mn = std::min(mn, v);
      std::set<std::string> distinct;
      residual(m, distinct);
      CHECK_MSG(states == distinct.size(), std::to_string(states) + " states, minimum " + std::to_string(distinct.size()));
    }
  }
  FstBuilder b;
  b.add("b", 1);
  CHECK_THROWS(b.add("a", 2), std::logic_error);
}

TEST(fst_best_first) {
  Rng r(2);
  for (int t = 0; t < 200; t++) {
    std::map<std::string, uint64_t> m;
    for (size_t n = r.below(80); n; n--) m[word(r, 3, 6)] = r.below(30);
    Bytes b = build(m);
    Fst f{Span(b)};
    std::string pre = word(r, 3, 2);
    std::vector<std::pair<uint64_t, std::string>> want;
    for (auto& [k, v] : m) if (k.compare(0, pre.size(), pre) == 0) want.push_back({v, k});
    std::sort(want.begin(), want.end());
    size_t k = r.below(10);
    auto got = f.best(pre, k);
    if (want.size() > k) want.resize(k);
    CHECK(got.size() == want.size());
    for (size_t i = 0; i < got.size(); i++) CHECK(got[i].first == want[i].second && got[i].second == want[i].first);
  }
}

TEST(levenshtein_automaton_against_dp) {
  Rng r(3);
  for (int t = 0; t < 1500; t++) {
    auto p = u(word(r, 3, 7));
    int k = int(r.below(4));
    bool tr = t % 2;
    LevAutomaton a(p, k, tr);
    for (int i = 0; i < 25; i++) {
      auto s = r.chance(0.6) ? p : u(word(r, 4, 8));
      for (size_t e = r.below(4); e; e--) {
        size_t at = r.below(s.size() + 1);
        if (r.chance(0.3) && at < s.size()) s.erase(at, 1);
        else if (r.chance(0.5) && at + 1 < s.size()) std::swap(s[at], s[at + 1]);
        else s.insert(at, 1, char32_t(U'a' + r.below(4)));
      }
      int st = a.start();
      for (char32_t c : s) if (st >= 0) st = a.step(st, c);
      int d = tr ? osa_distance(p, s) : levenshtein(p, s);
      CHECK((st >= 0 && a.accept(st)) == (d <= k));
      if (st >= 0 && d <= k) CHECK(a.distance(st) == d);
    }
  }
}

TEST(fuzzy_fst_intersection) {
  Rng r(4);
  for (int t = 0; t < 150; t++) {
    std::map<std::string, uint64_t> m;
    const char* extra[] = {"\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80"};
    for (int n = 0; n < 150; n++) { auto w = word(r, 3, 6); if (r.chance(0.3)) w.insert(r.below(w.size() + 1), extra[r.below(3)]); m[w] = uint64_t(n); }
    Bytes b = build(m);
    Fst f{Span(b)};
    auto q = word(r, 3, 6);
    if (r.chance(0.3)) q += extra[r.below(3)];
    size_t fixed = r.below(3);
    LevAutomaton a(u(q), int(r.below(3)), true, fixed);
    auto acc = [&](const std::string& s) {
      int st = 0;
      for (char32_t c : u(s)) if (st >= 0) st = a.step(st, c);
      return st >= 0 && a.accept(st);
    };
    std::vector<std::string> got, want;
    f.intersect(a, [&](const std::string& k, uint64_t v) { CHECK(m[k] == v); got.push_back(k); return true; });
    for (auto& [k, v] : m) if (acc(k)) want.push_back(k);
    CHECK(got == want);
    for (auto& k : got) CHECK(u(k).substr(0, std::min(fixed, u(q).size())) == u(q).substr(0, fixed));
  }
}

namespace {
std::string random_regex(Rng& r, int depth) {
  switch (depth <= 0 ? r.below(3) : r.below(8)) {
    case 0: return std::string(1, char('a' + r.below(3)));
    case 1: return r.chance(0.5) ? "." : "[^a]";
    case 2: return r.chance(0.5) ? "[a-b]" : "[bc]";
    case 3: case 4: return random_regex(r, depth - 1) + random_regex(r, depth - 1);
    case 5: return "(" + random_regex(r, depth - 1) + "|" + random_regex(r, depth - 1) + ")";
    case 6: return "(" + random_regex(r, depth - 1) + ")" + (r.chance(0.4) ? "*" : r.chance(0.5) ? "+" : "?");
    default: return "(" + random_regex(r, depth - 1) + "){" + std::to_string(r.below(2)) + "," + std::to_string(1 + r.below(3)) + "}";
  }
}
}  // namespace

TEST(regex_against_backtracking) {
  Rng r(5);
  for (int t = 0; t < 1500; t++) {
    auto re = random_regex(r, 4);
    auto tree = parse_regex(re);
    RegexAutomaton a(tree);
    for (int i = 0; i < 20; i++) {
      auto s = word(r, 4, 7);
      CHECK_MSG(a.full_match(s) == regex_oracle(tree, u(s)), re + " on " + s);
    }
  }
  for (auto [re, s, want] : {std::tuple{"colou?r", "color", true}, {"colou?r", "colouur", false}, {"\\d{3}-\\d+", "123-4567", true},
                             {"\\d{3}-\\d+", "12-4567", false}, {"[^\\s]+", "a b", false}, {"a{2}", "aa", true}, {"", "", true}, {"\\.x", ".x", true}, {"[]a]+", "]a", true}})
    CHECK_MSG(RegexAutomaton(parse_regex(re)).full_match(s) == want, re);
  for (auto [bad, pos] : {std::pair{"(a", 2}, {"a)", 1}, {"*a", 0}, {"[a", 2}, {"a{2,1}", 6}, {"a{99}", 5}, {"[b-a]", 4}, {"a\\", 2}}) {
    try { parse_regex(bad); CHECK_MSG(false, bad); } catch (const RegexError& e) { CHECK_MSG(int(e.pos) == pos, std::string(bad) + " at " + std::to_string(e.pos)); }
  }
}

TEST(trigram_plan_is_sound) {
  Rng r(6);
  long pruned = 0, total = 0;
  for (int t = 0; t < 2500; t++) {
    auto re = random_regex(r, 5);
    auto tree = parse_regex(re);
    GramQuery q = plan_trigrams(tree);
    RegexAutomaton a(regex_cat({regex_any_star(), tree, regex_any_star()}));
    for (int i = 0; i < 12; i++) {
      auto s = word(r, 4, 14);
      std::set<std::string> have;
      for (size_t k = 0; k + 3 <= s.size(); k++) have.insert(s.substr(k, 3));
      bool m = a.full_match(s);
      if (m) CHECK_MSG(q.matches(have), re + " on " + s + " plan " + q.str());
      total++;
      pruned += !m && !q.matches(have);
    }
  }
  CHECK_MSG(pruned > total / 200, std::to_string(pruned) + " of " + std::to_string(total));  // the plan rules something out
  CHECK(plan_trigrams(parse_regex("catalogue")).grams.size() == 7);
  CHECK(plan_trigrams(parse_regex("card|book")).op == GramQuery::Or);
  CHECK(plan_trigrams(parse_regex("a.b")).op == GramQuery::All);
  CHECK(plan_trigrams(parse_regex("index.*card")).matches({"ind", "nde", "dex", "car", "ard"}));
  CHECK(!plan_trigrams(parse_regex("index.*card")).matches({"ind", "nde", "dex", "car"}));
}
