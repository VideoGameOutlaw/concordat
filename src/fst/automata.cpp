#include "fst/automata.hpp"

#include <algorithm>
#include <functional>

#include "text/unicode.hpp"

namespace cc {

LevAutomaton::LevAutomaton(std::u32string p, int k, bool tr, size_t fixed)
    : p_(std::move(p)), n_(p_.size()), k_(k), tr_(tr), fixed_(std::min(fixed, p_.size())), alpha_(p_) {
  std::sort(alpha_.begin(), alpha_.end());
  alpha_.erase(std::unique(alpha_.begin(), alpha_.end()), alpha_.end());
  std::vector<uint8_t> row;
  for (size_t i = 0; i <= n_; i++) row.push_back(uint8_t(std::min<size_t>(i, size_t(k_) + 1)));
  if (tr_) {
    for (size_t i = 0; i <= n_; i++) row.push_back(uint8_t(k_ + 1));
    row.push_back(255);
    row.push_back(255);
  }
  row.push_back(0);  // depth, clipped to the fixed prefix length
  intern(row);
}

int LevAutomaton::intern(std::vector<uint8_t> row) {
  auto [it, fresh] = ids_.emplace(row, int(row_.size()));
  if (fresh) {
    row_.push_back(std::move(row));
    next_.emplace_back();
  }
  return it->second;
}

int LevAutomaton::step(int state, char32_t c) {
  auto a = std::lower_bound(alpha_.begin(), alpha_.end(), c);
  uint32_t cls = a != alpha_.end() && *a == c ? uint32_t(a - alpha_.begin()) : 0xFFFE;
  auto hit = next_[size_t(state)].find(cls);
  if (hit != next_[size_t(state)].end()) return hit->second;
  const auto old = row_[size_t(state)];
  size_t depth = old.back();
  int res = -1;
  if (!(depth < fixed_ && p_[depth] != c)) {
    uint8_t cap = uint8_t(k_ + 1);
    std::vector<uint8_t> nw(n_ + 1);
    nw[0] = std::min<uint8_t>(cap, uint8_t(old[0] + 1));
    uint32_t lastc = tr_ ? old[2 * n_ + 2] | uint32_t(old[2 * n_ + 3]) << 8 : 0xFFFF;
    uint8_t low = nw[0];
    for (size_t i = 1; i <= n_; i++) {
      int v = std::min({old[i] + 1, nw[i - 1] + 1, old[i - 1] + (p_[i - 1] == c ? 0 : 1)});
      if (tr_ && i > 1 && p_[i - 2] == c && lastc < alpha_.size() && alpha_[lastc] == p_[i - 1])
        v = std::min(v, old[n_ + 1 + i - 2] + 1);
      nw[i] = uint8_t(std::min<int>(v, cap));
      low = std::min(low, nw[i]);
    }
    if (low <= k_) {
      if (tr_) {
        nw.insert(nw.end(), old.begin(), old.begin() + std::ptrdiff_t(n_) + 1);
        nw.push_back(uint8_t(cls));
        nw.push_back(uint8_t(cls >> 8));
      }
      nw.push_back(uint8_t(std::min(fixed_, depth + 1)));
      res = intern(std::move(nw));
    }
  }
  next_[size_t(state)][cls] = res;
  return res;
}

int levenshtein(const std::u32string& a, const std::u32string& b) {
  std::vector<int> r(b.size() + 1);
  for (size_t j = 0; j <= b.size(); j++) r[j] = int(j);
  for (size_t i = 1; i <= a.size(); i++) {
    int diag = r[0];
    r[0] = int(i);
    for (size_t j = 1; j <= b.size(); j++) {
      int t = r[j];
      r[j] = std::min({r[j] + 1, r[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0 : 1)});
      diag = t;
    }
  }
  return r[b.size()];
}

int osa_distance(const std::u32string& a, const std::u32string& b) {
  std::vector<std::vector<int>> d(a.size() + 1, std::vector<int>(b.size() + 1));
  for (size_t i = 0; i <= a.size(); i++)
    for (size_t j = 0; j <= b.size(); j++) {
      if (!i || !j) { d[i][j] = int(i + j); continue; }
      d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
    }
  return d[a.size()][b.size()];
}

// --- regular expressions ---

namespace {

using Ranges = std::vector<std::pair<char32_t, char32_t>>;

RegexTree mk(RegexNode::Op op, std::vector<RegexTree> k = {}) {
  auto n = std::make_shared<RegexNode>();
  n->op = op;
  n->kids = std::move(k);
  return n;
}

RegexTree chars(Ranges r) {
  std::sort(r.begin(), r.end());
  Ranges o;
  for (auto& x : r) {
    if (!o.empty() && x.first <= o.back().second + 1) o.back().second = std::max(o.back().second, x.second);
    else o.push_back(x);
  }
  auto n = mk(RegexNode::Char);
  n->set = std::move(o);
  return n;
}

Ranges negate(const RegexTree& t) {
  Ranges o;
  char32_t at = 0;
  for (auto& [a, b] : t->set) {
    if (a > at) o.push_back({at, a - 1});
    at = b + 1;
  }
  if (at <= 0x10FFFF) o.push_back({at, 0x10FFFF});
  return o;
}

Ranges named(char32_t c) {
  if (c == 'd') return {{'0', '9'}};
  if (c == 'w') return {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}};
  return {{'\t', '\r'}, {' ', ' '}};
}

struct Re {
  std::u32string s;
  size_t i = 0;
  int copies = 0;
  [[noreturn]] void fail(const std::string& m) const { throw RegexError(m, i); }
  bool more() const { return i < s.size(); }
  RegexTree alt(int depth) {
    if (depth > 100) fail("regular expression nested too deeply");
    std::vector<RegexTree> k{cat(depth)};
    while (more() && s[i] == '|') { i++; k.push_back(cat(depth)); }
    return k.size() == 1 ? k[0] : mk(RegexNode::Alt, k);
  }
  RegexTree cat(int depth) {
    std::vector<RegexTree> k;
    while (more() && s[i] != '|' && s[i] != ')') k.push_back(rep(depth));
    return regex_cat(k);
  }
  size_t number() {
    size_t v = 0, n = 0;
    while (more() && s[i] >= '0' && s[i] <= '9' && n < 4) { v = v * 10 + size_t(s[i++] - '0'); n++; }
    if (!n) fail("number expected in repeat");
    return v;
  }
  RegexTree rep(int depth) {
    RegexTree a = atom(depth);
    while (more()) {
      char32_t c = s[i];
      if (c == '*') { i++; a = mk(RegexNode::Star, {a}); }
      else if (c == '+') { i++; a = regex_cat({a, mk(RegexNode::Star, {a})}); }
      else if (c == '?') { i++; a = mk(RegexNode::Alt, {a, mk(RegexNode::Empty)}); }
      else if (c == '{') {
        i++;
        size_t lo = number(), hi = lo;
        bool open = false;
        if (more() && s[i] == ',') { i++; if (more() && s[i] != '}') hi = number(); else open = true; }
        if (!more() || s[i] != '}') fail("'}' expected");
        i++;
        if (hi < lo) fail("repeat bounds reversed");
        if (hi > 64) fail("repeat count above 64");
        std::vector<RegexTree> k(lo, a);
        if (open) k.push_back(mk(RegexNode::Star, {a}));
        RegexTree tail = mk(RegexNode::Empty);
        for (size_t x = lo; x < hi; x++) tail = mk(RegexNode::Alt, {regex_cat({a, tail}), mk(RegexNode::Empty)});
        if (hi > lo) k.push_back(tail);
        a = regex_cat(k);
      } else break;
    }
    return a;
  }
  char32_t escape() {
    if (!more()) fail("unfinished escape");
    char32_t c = s[i++];
    return c == 'n' ? U'\n' : c == 't' ? U'\t' : c;
  }
  RegexTree atom(int depth) {
    char32_t c = s[i];
    if (c == '(') {
      i++;
      RegexTree t = alt(depth + 1);
      if (!more()) fail("')' expected");
      i++;
      return t;
    }
    if (c == '*' || c == '+' || c == '?' || c == '{') fail("nothing to repeat");
    i++;
    if (c == '.') return chars({{0, 0x10FFFF}});
    if (c == '\\') {
      char32_t e = more() ? s[i] : 0;
      if (e == 'd' || e == 'w' || e == 's') { i++; return chars(named(e)); }
      e = escape();
      return chars({{e, e}});
    }
    if (c != '[') return chars({{c, c}});
    bool neg = more() && s[i] == '^';
    if (neg) i++;
    Ranges r;
    bool first = true;
    while (more() && (s[i] != ']' || first)) {
      first = false;
      char32_t a = s[i++];
      if (a == '\\') {
        char32_t e = more() ? s[i] : 0;
        if (e == 'd' || e == 'w' || e == 's') {
          i++;
          for (auto& x : named(e)) r.push_back(x);
          continue;
        }
        a = escape();
      }
      char32_t b = a;
      if (i + 1 < s.size() && s[i] == '-' && s[i + 1] != ']') {
        i++;
        b = s[i++];
        if (b == '\\') b = escape();
        if (b < a) fail("class range reversed");
      }
      r.push_back({a, b});
    }
    if (!more()) fail("']' expected");
    i++;
    RegexTree t = chars(r);
    return neg ? chars(negate(t)) : t;
  }
};

}  // namespace

RegexTree regex_cat(std::vector<RegexTree> k) {
  if (k.empty()) return mk(RegexNode::Empty);
  return k.size() == 1 ? k[0] : mk(RegexNode::Cat, std::move(k));
}

RegexTree regex_any_star() { return mk(RegexNode::Star, {chars({{0, 0x10FFFF}})}); }

RegexTree regex_literal(std::u32string_view s) {
  std::vector<RegexTree> k;
  for (char32_t c : s) k.push_back(chars({{c, c}}));
  return regex_cat(k);
}

RegexTree parse_regex(std::string_view s) {
  Re r{utf8_decode(s)};
  RegexTree t = r.alt(0);
  if (r.more()) r.fail("unmatched ')'");
  return t;
}

RegexTree wildcard_tree(std::string_view s) {
  std::vector<RegexTree> k;
  std::u32string u = utf8_decode(s);
  for (size_t i = 0; i < u.size(); i++) {
    if (u[i] == '*') k.push_back(regex_any_star());
    else if (u[i] == '?') k.push_back(chars({{0, 0x10FFFF}}));
    else {
      if (u[i] == '\\' && i + 1 < u.size()) i++;
      k.push_back(chars({{u[i], u[i]}}));
    }
  }
  return regex_cat(k);
}

bool regex_oracle(const RegexTree& t, const std::u32string& s) {
  // Set of end positions reachable from a set of starts.
  std::function<std::set<size_t>(const RegexNode&, const std::set<size_t>&)> go = [&](const RegexNode& n, const std::set<size_t>& in) {
    std::set<size_t> o;
    switch (n.op) {
      case RegexNode::Empty: return in;
      case RegexNode::Char:
        for (size_t i : in)
          if (i < s.size())
            for (auto& [a, b] : n.set) if (s[i] >= a && s[i] <= b) o.insert(i + 1);
        return o;
      case RegexNode::Cat: {
        o = in;
        for (auto& k : n.kids) o = go(*k, o);
        return o;
      }
      case RegexNode::Alt:
        for (auto& k : n.kids) { auto x = go(*k, in); o.insert(x.begin(), x.end()); }
        return o;
      case RegexNode::Star: {
        o = in;
        for (auto cur = in; !cur.empty();) {
          auto x = go(*n.kids[0], cur);
          cur.clear();
          for (size_t i : x) if (o.insert(i).second) cur.insert(i);
        }
        return o;
      }
    }
    return o;
  };
  return go(*t, {0}).count(s.size()) > 0;
}

RegexAutomaton::RegexAutomaton(const RegexTree& t) : keep_(t) {
  Frag f = build(*t);
  final_ = f.out;
  std::set<int> s;
  close(f.in, s);
  intern(s);
}

RegexAutomaton::Frag RegexAutomaton::build(const RegexNode& n) {
  if (nfa_.size() > 20000) throw RegexError("regular expression too large", 0);
  auto add = [&] { nfa_.emplace_back(); return int(nfa_.size()) - 1; };
  switch (n.op) {
    case RegexNode::Cat: {
      Frag f = build(*n.kids[0]);
      for (size_t i = 1; i < n.kids.size(); i++) {
        Frag g = build(*n.kids[i]);
        nfa_[size_t(f.out)].out = g.in;
        f.out = g.out;
      }
      return f;
    }
    case RegexNode::Alt: {
      Frag f = build(*n.kids[0]);
      for (size_t i = 1; i < n.kids.size(); i++) {
        Frag g = build(*n.kids[i]);
        int a = add(), b = add();
        nfa_[size_t(a)].out = f.in;
        nfa_[size_t(a)].out1 = g.in;
        nfa_[size_t(f.out)].out = b;
        nfa_[size_t(g.out)].out = b;
        f = {a, b};
      }
      return f;
    }
    case RegexNode::Star: {
      Frag f = build(*n.kids[0]);
      int a = add(), b = add();
      nfa_[size_t(a)].out = f.in;
      nfa_[size_t(a)].out1 = b;
      nfa_[size_t(f.out)].out = a;
      return {a, b};
    }
    default: {
      int a = add(), b = add();
      nfa_[size_t(a)].out = b;
      if (n.op == RegexNode::Char) nfa_[size_t(a)].ch = &n;
      return {a, b};
    }
  }
}

void RegexAutomaton::close(int s, std::set<int>& o) const {
  std::vector<int> st{s};
  while (!st.empty()) {
    int x = st.back();
    st.pop_back();
    if (x < 0 || !o.insert(x).second) continue;
    const Nfa& n = nfa_[size_t(x)];
    if (n.ch) continue;
    st.push_back(n.out);
    st.push_back(n.out1);
  }
}

int RegexAutomaton::intern(const std::set<int>& s) {
  std::vector<int> v(s.begin(), s.end());
  auto [it, fresh] = ids_.emplace(v, int(sets_.size()));
  if (fresh) {
    if (sets_.size() > 10000) throw RegexError("regular expression needs too many states", 0);
    sets_.push_back(v);
    accept_.push_back(s.count(final_) > 0);
    next_.emplace_back();
  }
  return it->second;
}

int RegexAutomaton::step(int state, char32_t c) {
  auto hit = next_[size_t(state)].find(c);
  if (hit != next_[size_t(state)].end()) return hit->second;
  std::set<int> o;
  for (int x : sets_[size_t(state)]) {
    const Nfa& n = nfa_[size_t(x)];
    if (!n.ch) continue;
    for (auto& [a, b] : n.ch->set)
      if (c >= a && c <= b) { close(n.out, o); break; }
  }
  int r = o.empty() ? -1 : intern(o);
  next_[size_t(state)][c] = r;
  return r;
}

bool RegexAutomaton::full_match(std::string_view s) {
  int st = 0;
  for (size_t i = 0; i < s.size();) {
    st = step(st, utf8_next(s, i));
    if (st < 0) return false;
  }
  return accept(st);
}

// --- trigram planning ---

namespace {

using Strs = std::set<std::u32string>;

GramQuery all() { return {}; }

GramQuery both(GramQuery a, GramQuery b) {
  if (a.op == GramQuery::None || b.op == GramQuery::None) return {GramQuery::None, {}, {}};
  if (a.op == GramQuery::All) return b;
  if (b.op == GramQuery::All) return a;
  GramQuery q{GramQuery::And, {}, {}};
  for (auto* x : {&a, &b}) {
    if (x->op == GramQuery::And) {
      q.grams.insert(x->grams.begin(), x->grams.end());
      for (auto& k : x->kids) q.kids.push_back(k);
    } else q.kids.push_back(*x);
  }
  return q;
}

GramQuery either(GramQuery a, GramQuery b) {
  if (a.op == GramQuery::None) return b;
  if (b.op == GramQuery::None) return a;
  if (a.op == GramQuery::All || b.op == GramQuery::All) return all();
  GramQuery q{GramQuery::Or, {}, {}};
  for (auto* x : {&a, &b}) {
    if (x->op == GramQuery::Or) for (auto& k : x->kids) q.kids.push_back(k);
    else q.kids.push_back(*x);
  }
  return q;
}

GramQuery grams_of(const Strs& set) {
  GramQuery q{GramQuery::None, {}, {}};
  for (auto& s : set) {
    if (s.size() < 3) return all();
    GramQuery g{GramQuery::And, {}, {}};
    for (size_t i = 0; i + 3 <= s.size(); i++) g.grams.insert(utf8_encode(s.substr(i, 3)));
    q = either(q, g);
  }
  return q;
}

struct Info {
  bool exact = false;  // `strs` is the whole language
  Strs strs, pre, suf; // pre/suf: every match starts/ends with one of these
  bool empty = false;
  GramQuery match;
};

Strs cross(const Strs& a, const Strs& b) {
  Strs o;
  for (auto& x : a) for (auto& y : b) o.insert(x + y);
  return o;
}

void trim(Info& f) {
  // Keep prefixes and suffixes short, recording any trigram facts that would be lost.
  auto cut = [&](Strs& s, bool front) {
    if (s.empty()) s.insert(U"");
    f.match = both(f.match, grams_of(s));
    for (size_t len = 2;; len--) {
      Strs o;
      for (auto& x : s) o.insert(x.size() <= len ? x : front ? x.substr(0, len) : x.substr(x.size() - len));
      s = o;
      if (s.size() <= 16 || !len) break;
    }
  };
  if (f.exact && (f.strs.size() > 16 || std::any_of(f.strs.begin(), f.strs.end(), [](auto& x) { return x.size() > 12; }))) {
    f.exact = false;
    f.pre = f.suf = f.strs;
    f.strs.clear();
  }
  if (!f.exact) {
    cut(f.pre, true);
    cut(f.suf, false);
  }
}

Info analyze(const RegexNode& n) {
  Info f;
  switch (n.op) {
    case RegexNode::Empty:
      f.exact = f.empty = true;
      f.strs = {U""};
      return f;
    case RegexNode::Char: {
      size_t count = 0;
      for (auto& [a, b] : n.set) count += b - a + 1;
      if (count == 0) { f.exact = true; return f; }
      if (count <= 8) {
        f.exact = true;
        for (auto& [a, b] : n.set) for (char32_t c = a; c <= b; c++) f.strs.insert(std::u32string(1, c));
      } else {
        f.pre = f.suf = {U""};
      }
      return f;
    }
    case RegexNode::Cat: {
      f = analyze(*n.kids[0]);
      for (size_t i = 1; i < n.kids.size(); i++) {
        Info g = analyze(*n.kids[i]), r;
        r.empty = f.empty && g.empty;
        r.match = both(f.match, g.match);
        if (f.exact && g.exact) {
          r.exact = true;
          r.strs = cross(f.strs, g.strs);
        } else {
          Strs fs = f.exact ? f.strs : f.suf, gp = g.exact ? g.strs : g.pre;
          r.pre = f.exact ? cross(f.strs, gp) : f.pre;
          r.suf = g.exact ? cross(fs, g.strs) : g.suf;
          // With neither side exact, what straddles the boundary still has to appear.
          if (!f.exact && !g.exact) r.match = both(r.match, grams_of(cross(fs, gp)));
        }
        trim(r);
        f = std::move(r);
      }
      return f;
    }
    case RegexNode::Alt: {
      f = analyze(*n.kids[0]);
      for (size_t i = 1; i < n.kids.size(); i++) {
        Info g = analyze(*n.kids[i]), r;
        r.empty = f.empty || g.empty;
        if (f.exact && g.exact) {
          r.exact = true;
          r.strs = f.strs;
          r.strs.insert(g.strs.begin(), g.strs.end());
          r.match = either(f.match, g.match);
          if (f.match.op == GramQuery::All && g.match.op == GramQuery::All) r.match = all();
        } else {
          for (auto* x : {&f, &g})
            if (x->exact) {
              x->match = both(x->match, grams_of(x->strs));
              x->pre = x->suf = x->strs;
            }
          r.pre = f.pre;
          r.pre.insert(g.pre.begin(), g.pre.end());
          r.suf = f.suf;
          r.suf.insert(g.suf.begin(), g.suf.end());
          r.match = either(f.match, g.match);
        }
        trim(r);
        f = std::move(r);
      }
      return f;
    }
    case RegexNode::Star:
      f.empty = true;
      f.pre = f.suf = {U""};
      return f;
  }
  return f;
}

}  // namespace

GramQuery plan_trigrams(const RegexTree& t) {
  Info f = analyze(*t);
  if (f.exact) return both(f.match, grams_of(f.strs));
  return both(f.match, both(grams_of(f.pre), grams_of(f.suf)));
}

bool GramQuery::matches(const std::set<std::string>& have) const {
  switch (op) {
    case All: return true;
    case None: return false;
    case And:
      for (auto& g : grams) if (!have.count(g)) return false;
      for (auto& k : kids) if (!k.matches(have)) return false;
      return true;
    case Or:
      for (auto& k : kids) if (k.matches(have)) return true;
      return false;
  }
  return true;
}

std::string GramQuery::str() const {
  if (op == All) return "ALL";
  if (op == None) return "NONE";
  std::string o, sep = op == And ? " AND " : " OR ";
  auto put = [&](const std::string& s) { o += (o.empty() ? "" : sep) + s; };
  for (auto& g : grams) put("\"" + g + "\"");
  for (auto& k : kids) put("(" + k.str() + ")");
  return o;
}

}  // namespace cc
