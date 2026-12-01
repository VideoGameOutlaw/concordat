#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

#include "query/ast.hpp"
#include "text/unicode.hpp"

namespace cc {

QPtr make_query(Query::Kind k, std::string field, std::string text) {
  auto q = std::make_shared<Query>();
  q->kind = k;
  q->field = std::move(field);
  q->text = std::move(text);
  return q;
}

QPtr make_bool(std::vector<std::pair<Occur, QPtr>> c, int min_should) {
  auto q = make_query(Query::Bool);
  for (auto& [o, k] : c) {
    q->occ.push_back(o);
    q->kids.push_back(k);
  }
  q->n = min_should;
  return q;
}

bool is_span(const Query& q) { return q.kind >= Query::SpanTerm && q.kind <= Query::SpanOr; }

std::string QueryError::pretty() const {
  size_t col = 0;
  for (size_t i = 0; i < pos && i < query.size();) { utf8_next(query, i); col++; }
  return std::string(what()) + "\n  " + query + "\n  " + std::string(col, ' ') + "^";
}

static int64_t days_from_civil(int64_t y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

std::optional<double> parse_date(std::string_view s) {
  int part[3] = {0, 1, 1};
  size_t i = 0;
  for (int k = 0; k < 3; k++) {
    size_t w = k ? 2 : 4;
    if (i + w > s.size()) return std::nullopt;
    for (size_t j = 0; j < w; j++) if (s[i + j] < '0' || s[i + j] > '9') return std::nullopt;
    part[k] = std::atoi(std::string(s.substr(i, w)).c_str());
    i += w;
    if (i == s.size()) {
      static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
      bool leap = part[0] % 4 == 0 && (part[0] % 100 || part[0] % 400 == 0);
      if (part[1] < 1 || part[1] > 12 || part[2] < 1 || part[2] > dm[part[1] - 1] + (leap && part[1] == 2)) return std::nullopt;
      return double(days_from_civil(part[0], part[1], part[2])) * 86400;
    }
    if (s[i++] != '-') return std::nullopt;
  }
  return std::nullopt;
}

std::string date_string(double sec) {
  int64_t z = int64_t(std::floor(sec / 86400)) + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9, y = yoe + era * 400 + (m <= 2);
  char b[40];
  std::snprintf(b, sizeof b, "%04lld-%02lld-%02lld", (long long)y, (long long)m, (long long)d);
  return b;
}

namespace {

// Recursive descent straight over the characters; `i` is always the byte position reported in errors.
struct P {
  std::string_view s;
  const Config& cfg;
  const ParseOptions& opt;
  Analyzer an;
  size_t i = 0;
  int depth = 0;
  std::string field{};  // current field scope, empty = defaults

  [[noreturn]] void fail(const std::string& m, size_t at) const { throw QueryError(m, at, std::string(s)); }
  [[noreturn]] void fail(const std::string& m) const { fail(m, i); }
  void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++; }
  bool at(char c) const { return i < s.size() && s[i] == c; }
  bool eat(char c) { if (at(c)) { i++; return true; } return false; }
  void expect(char c) { ws(); if (!eat(c)) fail(std::string("expected '") + c + "'"); }
  static bool special(char c) { return std::string_view(" \t\r\n()[]{}\"^~:/,").find(c) != std::string_view::npos; }
  bool keyword(std::string_view w) {
    if (s.substr(i, w.size()) != w) return false;
    return i + w.size() == s.size() || special(s[i + w.size()]);
  }
  bool word_op(std::string_view w) {
    ws();
    if (!keyword(w)) return false;
    i += w.size();
    return true;
  }
  std::string raw_word(bool& escaped) {
    std::string o;
    while (i < s.size() && !special(s[i])) {
      if (s[i] == '\\') {
        if (i + 1 >= s.size()) fail("unfinished escape");
        escaped = true;
        o += s[i++];
      }
      o += s[i++];
    }
    return o;
  }
  static std::string unescape(const std::string& w) {
    std::string o;
    for (size_t k = 0; k < w.size(); k++) {
      if (w[k] == '\\' && k + 1 < w.size()) k++;
      o += w[k];
    }
    return o;
  }
  double number() {
    ws();
    size_t st = i;
    while (i < s.size() && (std::isdigit(uint8_t(s[i])) || s[i] == '.' || s[i] == '-' || s[i] == '+' || s[i] == 'e' || s[i] == 'E')) i++;
    std::string t(s.substr(st, i - st));
    char* end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    if (t.empty() || *end || !std::isfinite(v)) fail("number expected", st);
    return v;
  }
  int integer(int lo, int hi) {
    size_t st = i;
    double v = number();
    if (v != std::floor(v) || v < lo || v > hi) fail("whole number from " + std::to_string(lo) + " to " + std::to_string(hi) + " expected", st);
    return int(v);
  }

  std::vector<std::string> fields() const {
    if (!field.empty()) return {field};
    if (!opt.default_fields.empty()) return opt.default_fields;
    std::vector<std::string> o;
    for (auto& f : cfg.fields) if (f.type == FieldType::Text) o.push_back(f.name);
    if (o.empty()) o.push_back("text");
    return o;
  }
  // Builds one clause per target field and adds them up.
  template <class F>
  QPtr per_field(F make) {
    std::vector<std::pair<Occur, QPtr>> c;
    for (auto& f : fields()) {
      QPtr q = make(f);
      if (q && q->kind != Query::None) c.push_back({Occur::Should, q});
    }
    if (c.empty()) return make_query(Query::None);
    return c.size() == 1 ? c[0].second : make_bool(c);
  }
  FieldType type_of(const std::string& f) const {
    int k = cfg.field(f);
    return k < 0 ? FieldType::Text : cfg.fields[size_t(k)].type;
  }
  double field_number(const std::string& t, size_t where) const {
    if (auto d = parse_date(t); d && t.size() > 4) return *d;
    char* end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    if (t.empty() || *end || !std::isfinite(v)) fail("\"" + t + "\" is not a number or a date", where);
    return v;
  }
  QPtr term_for(const std::string& f, const std::string& w, size_t where) {
    switch (type_of(f)) {
      case FieldType::Keyword: return make_query(Query::Term, f, w);
      case FieldType::Number: {
        auto q = make_query(Query::NumRange, f);
        q->lo = q->hi = field_number(w, where);
        return q;
      }
      case FieldType::Geo: case FieldType::Vector:
        fail("field \"" + f + "\" is " + type_name(type_of(f)) + "; use " + (type_of(f) == FieldType::Geo ? "geo() or box()" : "knn()"), where);
      case FieldType::Text: break;
    }
    auto toks = an.analyze(w);
    if (toks.empty()) return make_query(Query::None);
    if (toks.size() > 1) return phrase_of(f, toks, 0);
    if (opt.synonyms) {
      std::vector<std::pair<Occur, QPtr>> c;
      for (auto& t : opt.synonyms->expand(toks[0].term)) c.push_back({Occur::Should, make_query(Query::Term, f, t)});
      if (c.size() > 1) return make_bool(c);
    }
    return make_query(Query::Term, f, toks[0].term);
  }
  QPtr phrase_of(const std::string& f, const std::vector<Token>& toks, int slop) {
    if (toks.empty()) return make_query(Query::None);
    if (toks.size() == 1) return make_query(Query::Term, f, toks[0].term);
    auto q = make_query(Query::Phrase, f);
    for (auto& t : toks) { q->terms.push_back(t.term); q->offsets.push_back(t.pos - toks[0].pos); }
    q->n = slop;
    return q;
  }
  void no_text(const std::string& f, const char* what, size_t where) {
    FieldType t = type_of(f);
    if (t != FieldType::Text && t != FieldType::Keyword) fail(std::string(what) + " does not apply to " + type_name(t) + " field \"" + f + "\"", where);
  }

  QPtr boosted(QPtr q) {
    ws();
    if (at('^')) {
      i++;
      size_t st = i;
      double b = number();
      if (b < 0 || b > 1e6) fail("boost must be between 0 and 1000000", st);
      if (q->boost != 1) { auto w = make_bool({{Occur::Must, q}}); w->boost = b; return w; }
      q->boost = b;
    }
    return q;
  }

  QPtr or_level() {
    if (++depth > 60) fail("query nested too deeply");
    std::vector<std::pair<Occur, QPtr>> c;
    bool any = false, explicit_or = false;
    for (;;) {
      ws();
      if (i >= s.size() || at(')') || at(',') || at(']')) break;
      size_t st = i;
      if (word_op("OR")) {
        if (!any) fail("OR needs a clause on its left", st);
        ws();
        if (i >= s.size() || at(')') || at(',')) fail("OR needs a clause on its right");
        explicit_or = true;
        continue;
      }
      auto parts = and_level();
      any = true;
      ws();
      bool group = parts.size() > 1;
      if (group) c.push_back({Occur::Should, make_bool(parts)});
      else c.push_back(parts[0]);
    }
    depth--;
    if (!any) fail(i >= s.size() ? "query expected" : "clause expected");
    if (opt.default_and && !explicit_or)
      for (auto& [o, q] : c) if (o == Occur::Should) o = Occur::Must;
    // Clauses that analysed away (stop words) are dropped, unless nothing else is left.
    std::vector<std::pair<Occur, QPtr>> kept;
    for (auto& x : c) if (x.second->kind != Query::None) kept.push_back(x);
    if (kept.empty()) return make_query(Query::None);
    if (kept.size() == 1 && (kept[0].first == Occur::Should || kept[0].first == Occur::Must)) return kept[0].second;
    if (std::all_of(kept.begin(), kept.end(), [](auto& x) { return x.first == Occur::Not; }))
      kept.insert(kept.begin(), {Occur::Must, make_query(Query::All)});
    return make_bool(kept);
  }

  std::vector<std::pair<Occur, QPtr>> and_level() {
    std::vector<std::pair<Occur, QPtr>> c;
    c.push_back(unary());
    while (true) {
      ws();
      size_t st = i;
      if (!word_op("AND")) { i = st; break; }
      ws();
      if (i >= s.size() || at(')')) fail("AND needs a clause on its right");
      c.push_back(unary());
    }
    if (c.size() > 1) {
      for (auto& [o, q] : c) if (o == Occur::Should) o = Occur::Must;
      c.erase(std::remove_if(c.begin(), c.end(), [](auto& x) { return x.second->kind == Query::None; }), c.end());
      if (c.empty()) c.push_back({Occur::Should, make_query(Query::None)});
      else if (std::all_of(c.begin(), c.end(), [](auto& x) { return x.first == Occur::Not; })) c.insert(c.begin(), {Occur::Must, make_query(Query::All)});
    }
    return c;
  }

  std::pair<Occur, QPtr> unary() {
    ws();
    size_t st = i;
    if (word_op("NOT") || eat('!')) {
      ws();
      if (i >= s.size()) fail("NOT needs a clause");
      if (++depth > 60) fail("query nested too deeply");
      auto [o, q] = unary();
      depth--;
      if (o == Occur::Not) return {Occur::Should, q};
      return {Occur::Not, q};
    }
    i = st;
    ws();
    if (eat('+')) return {Occur::Must, clause()};
    if (eat('-')) return {Occur::Not, clause()};
    if (eat('#')) return {Occur::Filter, clause()};
    return {Occur::Should, clause()};
  }

  QPtr clause() {
    ws();
    if (i >= s.size()) fail("clause expected");
    if (eat('(')) {
      QPtr q = or_level();
      expect(')');
      return boosted(q);
    }
    // field scope
    size_t st = i;
    bool esc = false;
    std::string w = raw_word(esc);
    if (!w.empty() && !esc && at(':')) {
      i++;
      std::string old = field;
      field = w;
      QPtr q;
      if (w == "_exists_") {
        field = old;
        bool e2 = false;
        size_t fs = i;
        std::string f = raw_word(e2);
        if (f.empty()) fail("field name expected", fs);
        q = boosted(make_query(Query::Exists, f));
      } else {
        q = clause();
      }
      field = old;
      return q;
    }
    if (!w.empty() && !esc && at('(')) {
      i = st;
      if (QPtr q = function(w, st)) return boosted(q);
      i = st;
      esc = false;
      w = raw_word(esc);
    }
    i = st;
    return boosted(atom());
  }

  QPtr atom() {
    size_t st = i;
    if (at('"')) {
      std::string t = quoted();
      int slop = 0;
      if (eat('~')) slop = integer(0, 100);
      return per_field([&](const std::string& f) -> QPtr {
        if (type_of(f) != FieldType::Text) return term_for(f, t, st);
        return phrase_of(f, an.analyze(t), slop);
      });
    }
    if (at('/')) {
      i++;
      RegexTree tree = regex_body(st);
      return per_field([&](const std::string& f) {
        no_text(f, "a regular expression", st);
        auto q = make_query(Query::Regex, f, std::string(s.substr(st + 1, i - st - 2)));
        q->tree = tree;
        return q;
      });
    }
    if (at('[') || at('{')) return range();
    if (at('>') || at('<')) {
      bool gt = s[i++] == '>', eq = eat('=');
      ws();
      size_t ns = i;
      bool esc = false;
      std::string w = unescape(raw_word(esc));
      if (w.empty()) fail("value expected");
      return make_range(gt ? w : "", gt ? "" : w, eq, eq, ns, ns);
    }
    bool esc = false;
    std::string w = raw_word(esc);
    if (w.empty()) fail(std::string("unexpected '") + s[i] + "'");
    if (w == "*") {
      if (field.empty()) return make_query(Query::All);
      return make_query(Query::Exists, field);
    }
    bool star = false, other = false;
    for (size_t k = 0; k < w.size(); k++) {
      if (w[k] == '\\') { k++; continue; }
      if (w[k] == '*' && k + 1 == w.size()) star = true;
      else if (w[k] == '*' || w[k] == '?') other = true;
    }
    if (star && !other) {
      std::string p = unescape(w.substr(0, w.size() - 1));
      return per_field([&](const std::string& f) {
        no_text(f, "a prefix", st);
        return make_query(Query::Prefix, f, type_of(f) == FieldType::Text ? an.normalize(p) : p);
      });
    }
    if (other) {
      return per_field([&](const std::string& f) {
        no_text(f, "a wildcard", st);
        std::string p = type_of(f) == FieldType::Text ? an.normalize(w) : w;
        auto q = make_query(Query::Wildcard, f, p);
        q->tree = wildcard_tree(p);
        return q;
      });
    }
    if (eat('~')) {
      int k = i < s.size() && std::isdigit(uint8_t(s[i])) ? integer(0, 3) : 2;
      std::string t = unescape(w);
      return per_field([&](const std::string& f) {
        no_text(f, "a fuzzy term", st);
        auto q = make_query(Query::Fuzzy, f, type_of(f) == FieldType::Text ? an.normalize(t) : t);
        q->n = k;
        return q;
      });
    }
    std::string t = unescape(w);
    return per_field([&](const std::string& f) { return term_for(f, t, st); });
  }

  std::string quoted() {
    size_t st = i++;
    std::string t;
    for (;;) {
      if (i >= s.size()) fail("unfinished quotation", st);
      if (s[i] == '\\' && i + 1 < s.size()) { i++; t += s[i++]; continue; }
      if (s[i] == '"') { i++; return t; }
      t += s[i++];
    }
  }
  RegexTree regex_body(size_t open) {
    size_t st = i;
    while (i < s.size() && s[i] != '/') i += s[i] == '\\' && i + 1 < s.size() ? 2 : 1;
    if (i >= s.size()) fail("unfinished regular expression", open);
    std::string body(s.substr(st, i - st));
    i++;
    try {
      RegexTree t = parse_regex(body);
      RegexAutomaton probe(t);
      return t;
    } catch (const RegexError& e) {
      size_t b = 0;
      for (size_t k = 0; k < e.pos && b < body.size(); k++) utf8_next(body, b);
      fail(std::string("regular expression: ") + e.what(), st + b);
    }
  }
  std::string bound_word(size_t& where) {
    ws();
    where = i;
    if (at('"')) return quoted();
    bool esc = false;
    std::string w = unescape(raw_word(esc));
    if (w.empty()) fail("range bound expected");
    return w == "*" && !esc ? "" : w;
  }
  QPtr range() {
    bool inc_lo = s[i++] == '[';
    size_t l, h;
    std::string lo = bound_word(l);
    if (!word_op("TO")) fail("TO expected between range bounds");
    std::string hi = bound_word(h);
    ws();
    bool inc_hi = at(']');
    if (!inc_hi && !at('}')) fail("']' or '}' expected");
    i++;
    return make_range(lo, hi, inc_lo, inc_hi, l, h);
  }
  QPtr make_range(const std::string& lo, const std::string& hi, bool il, bool ih, size_t wl, size_t wh) {
    return per_field([&](const std::string& f) {
      if (type_of(f) == FieldType::Number) {
        auto q = make_query(Query::NumRange, f);
        q->lo = lo.empty() ? -INFINITY : field_number(lo, wl);
        q->hi = hi.empty() ? INFINITY : field_number(hi, wh);
        q->inc_lo = il || lo.empty();
        q->inc_hi = ih || hi.empty();
        return q;
      }
      no_text(f, "a range", wl);
      auto q = make_query(Query::TermRange, f);
      bool text = type_of(f) == FieldType::Text;
      q->tlo = text ? an.normalize(lo) : lo;
      q->thi = text ? an.normalize(hi) : hi;
      q->inc_lo = il;
      q->inc_hi = ih;
      return q;
    });
  }

  std::string name_arg() {
    ws();
    size_t st = i;
    bool esc = false;
    std::string w = raw_word(esc);
    if (w.empty()) fail("name expected", st);
    return w;
  }
  void comma() { expect(','); }
  std::string typed_field(FieldType t) {
    ws();
    size_t st = i;
    std::string f = name_arg();
    if (cfg.field(f) < 0) fail("unknown field \"" + f + "\"", st);
    if (type_of(f) != t) fail("field \"" + f + "\" is " + type_name(type_of(f)) + ", not " + type_name(t), st);
    return f;
  }
  QPtr span_arg() {
    if (++depth > 60) fail("query nested too deeply");
    ws();
    size_t st = i;
    bool esc = false;
    std::string w = raw_word(esc);
    if (!w.empty() && at('(')) {
      i = st;
      QPtr q = function(w, st);
      if (!q || !is_span(*q)) fail("span expected", st);
      depth--;
      return q;
    }
    if (w.empty()) fail("span term expected", st);
    auto f = fields();
    if (type_of(f[0]) != FieldType::Text) fail("spans need a text field", st);
    auto toks = an.analyze(unescape(w));
    if (toks.size() != 1) fail("a span term must be a single word that is not a stop word", st);
    depth--;
    return make_query(Query::SpanTerm, f[0], toks[0].term);
  }

  QPtr function(const std::string& name, size_t st) {
    static const std::set<std::string> known{"geo", "box", "sub", "grep", "near", "onear", "first", "snot", "sor", "haschild", "hasparent",
                                             "knn", "const", "log1p", "gauss", "dismax", "atleast"};
    if (!known.count(name)) return nullptr;
    i += name.size() + 1;
    QPtr q;
    if (name == "geo") {
      q = make_query(Query::GeoDist, typed_field(FieldType::Geo));
      comma();
      size_t ls = i;
      q->lo = number();
      comma();
      q->hi = number();
      if (std::fabs(q->lo) > 90 || std::fabs(q->hi) > 180) fail("coordinates out of range", ls);
      comma();
      q->a = number();
      if (q->a < 0) fail("distance must not be negative");
    } else if (name == "box") {
      q = make_query(Query::GeoBox, typed_field(FieldType::Geo));
      for (double* d : {&q->lo, &q->a, &q->hi, &q->b}) { comma(); *d = number(); }
      if (q->lo > q->hi || q->a > q->b) fail("box corners must be south, west, north, east", st);
    } else if (name == "sub" || name == "grep") {
      ws();
      std::string body;
      RegexTree tree;
      if (name == "sub") {
        if (!at('"')) fail("quoted text expected");
        body = quoted();
        if (body.empty()) fail("empty substring", st);
      } else {
        size_t open = i;
        if (!eat('/')) fail("/regular expression/ expected");
        tree = regex_body(open);
        body = std::string(s.substr(open + 1, i - open - 2));
      }
      q = per_field([&](const std::string& f) {
        if (type_of(f) != FieldType::Text) fail("sub() and grep() need a text field", st);
        auto x = make_query(name == "sub" ? Query::Substring : Query::Grep, f, body);
        x->tree = tree;
        return x;
      });
    } else if (name == "near" || name == "onear") {
      q = make_query(Query::SpanNear);
      q->flag = name == "onear";
      q->kids.push_back(span_arg());
      for (;;) {
        comma();
        ws();
        size_t ns = i;
        if (i < s.size() && std::isdigit(uint8_t(s[i]))) {
          q->n = integer(0, 1000);
          ws();
          if (at(')')) break;
          i = ns;
        }
        q->kids.push_back(span_arg());
        if (q->kids.size() > (q->flag ? 8u : 5u)) fail(q->flag ? "at most eight spans" : "at most five unordered spans", ns);
      }
      if (q->kids.size() < 2) fail("at least two spans and a slop are needed", st);
    } else if (name == "first") {
      q = make_query(Query::SpanFirst);
      q->kids.push_back(span_arg());
      comma();
      q->n = integer(1, 1000000);
    } else if (name == "snot") {
      q = make_query(Query::SpanNot);
      q->kids.push_back(span_arg());
      comma();
      q->kids.push_back(span_arg());
    } else if (name == "sor") {
      q = make_query(Query::SpanOr);
      do q->kids.push_back(span_arg()); while ((ws(), eat(',')));
    } else if (name == "haschild" || name == "hasparent") {
      q = make_query(name == "haschild" ? Query::HasChild : Query::HasParent);
      std::string old = field;
      field.clear();
      q->kids.push_back(or_level());
      field = old;
    } else if (name == "knn") {
      q = make_query(Query::Knn, typed_field(FieldType::Vector));
      comma();
      expect('[');
      do q->vec.push_back(float(number())); while ((ws(), eat(',')));
      expect(']');
      size_t dim = cfg.fields[size_t(cfg.field(q->field))].dim;
      if (q->vec.size() != dim) fail("vector has " + std::to_string(q->vec.size()) + " numbers, the field has " + std::to_string(dim));
      comma();
      q->n = integer(1, 10000);
    } else if (name == "const") {
      q = make_query(Query::Const);
      q->kids.push_back(or_level());
      comma();
      q->lo = number();
      if (q->lo < 0) fail("score must not be negative");
    } else if (name == "log1p" || name == "gauss") {
      q = make_query(Query::Func, "", name);
      q->kids.push_back(or_level());
      comma();
      q->field = typed_field(FieldType::Number);
      if (name == "gauss") {
        comma();
        q->a = number();
        comma();
        q->b = number();
        if (q->b <= 0) fail("scale must be positive");
      }
    } else if (name == "dismax") {
      q = make_query(Query::DisMax);
      size_t ns;
      for (;;) {
        q->kids.push_back(or_level());
        ws();
        if (!eat(',')) break;
        ws();
        ns = i;
        size_t e = s.find(')', i);
        std::string t(s.substr(i, e == std::string_view::npos ? 0 : e - i));
        char* end = nullptr;
        double v = std::strtod(t.c_str(), &end);
        if (!t.empty() && !*end) {
          if (!(v >= 0 && v <= 1)) fail("tie must be between 0 and 1", ns);
          q->a = v;
          i = e;
          break;
        }
      }
    } else {  // atleast(n, clause, clause, ...)
      q = make_query(Query::Bool);
      q->n = integer(1, 64);
      while ((ws(), eat(','))) { q->kids.push_back(or_level()); q->occ.push_back(Occur::Should); }
      if (int(q->kids.size()) < q->n) fail("fewer clauses than the minimum", st);
    }
    expect(')');
    return q;
  }
};

}  // namespace

QPtr parse_query(std::string_view s, const Config& cfg, const ParseOptions& o) {
  size_t bad = utf8_error(s);
  if (bad != std::string_view::npos) throw QueryError("query is not valid UTF-8", bad, std::string(s));
  P p{s, cfg, o, Analyzer(cfg.analyzer)};
  QPtr q = p.or_level();
  p.ws();
  if (p.i != s.size()) p.fail(p.at(')') ? "unmatched ')'" : std::string("unexpected '") + s[p.i] + "'");
  return q;
}

std::string to_string(const Query& q) {
  auto list = [&](const char* name) {
    std::string o = std::string(name) + "(";
    for (size_t i = 0; i < q.kids.size(); i++) o += (i ? ", " : "") + to_string(*q.kids[i]);
    return o + ")";
  };
  std::string o;
  switch (q.kind) {
    case Query::None: o = "none"; break;
    case Query::All: o = "*"; break;
    case Query::Term: case Query::SpanTerm: o = q.field + ":" + q.text; break;
    case Query::Phrase:
      o = q.field + ":\"";
      for (size_t i = 0; i < q.terms.size(); i++) o += (i ? " " : "") + q.terms[i] + "@" + std::to_string(q.offsets[i]);
      o += "\"~" + std::to_string(q.n);
      break;
    case Query::Prefix: o = q.field + ":" + q.text + "*"; break;
    case Query::Wildcard: o = q.field + ":wild(" + q.text + ")"; break;
    case Query::Fuzzy: o = q.field + ":" + q.text + "~" + std::to_string(q.n); break;
    case Query::Regex: o = q.field + ":/" + q.text + "/"; break;
    case Query::TermRange: o = q.field + ":" + (q.inc_lo ? "[" : "{") + q.tlo + " TO " + q.thi + (q.inc_hi ? "]" : "}"); break;
    case Query::NumRange: o = q.field + ":" + (q.inc_lo ? "[" : "{") + format_number(q.lo) + " TO " + format_number(q.hi) + (q.inc_hi ? "]" : "}"); break;
    case Query::GeoDist: o = "geo(" + q.field + ")"; break;
    case Query::GeoBox: o = "box(" + q.field + ")"; break;
    case Query::Exists: o = "_exists_:" + q.field; break;
    case Query::Bool:
      o = "(";
      for (size_t i = 0; i < q.kids.size(); i++) o += (i ? " " : "") + std::string(q.occ[i] == Occur::Must ? "+" : q.occ[i] == Occur::Not ? "-" : q.occ[i] == Occur::Filter ? "#" : "") + to_string(*q.kids[i]);
      o += ")";
      if (q.n > 1) o += "@" + std::to_string(q.n);
      break;
    case Query::Const: o = list("const"); break;
    case Query::Func: o = list(q.text.c_str()); break;
    case Query::DisMax: o = list("dismax"); break;
    case Query::SpanNear: o = list(q.flag ? "onear" : "near") + "~" + std::to_string(q.n); break;
    case Query::SpanFirst: o = list("first") + "<" + std::to_string(q.n); break;
    case Query::SpanNot: o = list("snot"); break;
    case Query::SpanOr: o = list("sor"); break;
    case Query::Knn: o = "knn(" + q.field + ", " + std::to_string(q.n) + ")"; break;
    case Query::HasChild: o = list("haschild"); break;
    case Query::HasParent: o = list("hasparent"); break;
    case Query::Substring: o = q.field + ":sub(\"" + q.text + "\")"; break;
    case Query::Grep: o = q.field + ":grep(/" + q.text + "/)"; break;
  }
  if (q.boost != 1) o += "^" + format_number(q.boost);
  return o;
}

QPtr optimize(const QPtr& q) {
  auto r = std::make_shared<Query>(*q);
  for (auto& k : r->kids) k = optimize(k);
  if (r->kind != Query::Bool) return r;
  // Flatten a leading nested conjunction: ((a + b) + c) adds in the same order as (a + b + c).
  if (!r->kids.empty() && r->occ[0] == Occur::Must && r->kids[0]->kind == Query::Bool && r->kids[0]->boost == 1) {
    auto in = r->kids[0];
    if (std::all_of(in->occ.begin(), in->occ.end(), [](Occur o) { return o != Occur::Should; })) {
      r->kids.erase(r->kids.begin());
      r->occ.erase(r->occ.begin());
      r->kids.insert(r->kids.begin(), in->kids.begin(), in->kids.end());
      r->occ.insert(r->occ.begin(), in->occ.begin(), in->occ.end());
    }
  }
  std::vector<std::string> filters;
  std::vector<QPtr> kids;
  std::vector<Occur> occ;
  bool dead = false, scored = false;
  int should = 0;
  for (size_t i = 0; i < r->kids.size(); i++) {
    Occur o = r->occ[i];
    const QPtr& k = r->kids[i];
    bool none = k->kind == Query::None;
    if (none && (o == Occur::Must || o == Occur::Filter)) dead = true;
    if (none && (o == Occur::Not || o == Occur::Should)) {
      if (o == Occur::Should) continue;
      continue;
    }
    if (o == Occur::Filter || o == Occur::Not) {
      std::string key = std::string(o == Occur::Not ? "-" : "#") + to_string(*k);
      // Geo and vector clauses do not print all their parameters, so they are never treated as duplicates.
      bool opaque = key.find("geo(") != std::string::npos || key.find("box(") != std::string::npos || key.find("knn(") != std::string::npos ||
                    key.find("gauss(") != std::string::npos || key.find("const(") != std::string::npos || key.find("dismax(") != std::string::npos;
      if (!opaque && std::find(filters.begin(), filters.end(), key) != filters.end()) continue;
      filters.push_back(key);
    }
    scored |= o == Occur::Must || o == Occur::Should;
    should += o == Occur::Should;
    kids.push_back(k);
    occ.push_back(o);
  }
  bool required = std::any_of(occ.begin(), occ.end(), [](Occur o) { return o == Occur::Must || o == Occur::Filter; });
  int need = std::max(r->n, required ? 0 : 1);
  if (dead || kids.empty() || should < need) return make_query(Query::None);
  r->kids = kids;
  r->occ = occ;
  if (kids.size() == 1 && scored && r->boost == 1 && r->n <= 1) return kids[0];
  return r;
}

}  // namespace cc
