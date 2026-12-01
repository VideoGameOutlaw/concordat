#include "oracle.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>

#include "text/unicode.hpp"

using namespace cc;

Oracle::Oracle(const Snapshot& s, SimConfig sim) : sim_(sim) {
  Analyzer an(s.cfg.analyzer);
  for (auto& v : s.segs)
    for (uint32_t l = 0; l < v.seg->docs(); l++) {
      OracleDoc d;
      d.src = Json::parse(v.seg->source(l));
      d.id = d.src.get("id")->str;
      d.live = v.live(l);
      d.doc = v.base + l;
      for (auto& [f, x] : d.src.obj) {
        FieldType t = s.cfg.fields[size_t(s.cfg.field(f))].type;
        if (t == FieldType::Text) {
          d.text[f] = x.str;
          auto toks = an.analyze(x.str);
          d.len[f] = uint32_t(toks.size());
          for (auto& k : toks) d.words[f][k.term].push_back(k.pos);
        } else if (t == FieldType::Keyword) {
          std::set<std::string> set;
          if (x.kind == Json::Str) set.insert(x.str);
          else if (x.kind == Json::Bool) set.insert(x.b ? "true" : "false");
          else for (auto& e : x.arr) set.insert(e.str);
          d.keys[f].assign(set.begin(), set.end());
        } else if (t == FieldType::Number) d.num[f] = x.num;
        else if (t == FieldType::Geo) d.geo[f] = {geo_decode(geo_encode(x.get("lat")->num, 90), 90), geo_decode(geo_encode(x.get("lon")->num, 180), 180)};
        else for (auto& e : x.arr) d.vec[f].push_back(float(e.num));
      }
      docs_.push_back(std::move(d));
    }
  std::map<std::string, std::set<std::string>> voc;
  for (auto& d : docs_) {
    for (auto& [f, m] : d.words) for (auto& [t, p] : m) voc[f].insert(t);
    for (auto& [f, m] : d.keys) for (auto& t : m) voc[f].insert(t);
  }
  for (auto& [f, x] : voc) vocab_[f].assign(x.begin(), x.end());
}

TermStats Oracle::stats(const std::string& f, const std::string& t) {
  auto [it, fresh] = cache_.emplace(std::pair{f, t}, TermStats{});
  if (!fresh) return it->second;
  TermStats s;
  double with = 0;
  for (auto& d : docs_) {
    s.docs++;
    if (auto w = d.words.find(f); w != d.words.end())
      if (auto p = w->second.find(t); p != w->second.end()) { s.df++; s.cf += double(p->second.size()); }
    if (auto l = d.len.find(f); l != d.len.end()) { s.total += l->second; with += l->second > 0; }
    if (auto k = d.keys.find(f); k != d.keys.end()) {
      s.total += double(k->second.size());
      with += !k->second.empty();
      for (auto& x : k->second) if (x == t) { s.df++; s.cf++; }
    }
  }
  s.avg_len = with > 0 ? s.total / with : 1;
  return it->second = s;
}

double Oracle::term(const std::string& f, const std::string& t, double tf, const OracleDoc& d, double boost) {
  auto l = d.len.find(f);
  return Similarity(sim_, stats(f, t), boost).score(tf, l == d.len.end() ? 1 : l->second);
}

namespace {
std::vector<uint32_t> positions(const OracleDoc& d, const std::string& f, const std::string& t) {
  auto w = d.words.find(f);
  if (w == d.words.end()) return {};
  auto p = w->second.find(t);
  return p == w->second.end() ? std::vector<uint32_t>{} : p->second;
}
std::vector<std::string> terms_of(const OracleDoc& d, const std::string& f) {
  std::vector<std::string> o;
  if (auto w = d.words.find(f); w != d.words.end()) for (auto& [t, p] : w->second) o.push_back(t);
  if (auto k = d.keys.find(f); k != d.keys.end()) o = k->second;
  return o;
}
bool contains(const OracleDoc& d, const std::string& f, const std::string& t) {
  auto v = terms_of(d, f);
  return std::find(v.begin(), v.end(), t) != v.end();
}
// Every assignment of positions, tried.
uint32_t brute_phrase(const OracleDoc& d, const Query& q) {
  std::vector<std::vector<uint32_t>> pos;
  for (auto& t : q.terms) pos.push_back(positions(d, q.field, t));
  std::set<uint32_t> firsts;
  std::vector<uint32_t> pick;
  std::function<void()> go = [&] {
    size_t i = pick.size();
    if (i == pos.size()) {
      int64_t lo = INT64_MAX, hi = INT64_MIN;
      for (size_t k = 0; k < i; k++) { int64_t a = int64_t(pick[k]) - q.offsets[k]; lo = std::min(lo, a); hi = std::max(hi, a); }
      if (hi - lo <= q.n) firsts.insert(pick[0]);
      return;
    }
    for (uint32_t p : pos[i]) {
      bool clash = false;
      for (size_t k = 0; k < i; k++) clash |= q.terms[k] == q.terms[i] && pick[k] == p;
      if (clash) continue;
      pick.push_back(p);
      go();
      pick.pop_back();
    }
  };
  go();
  return uint32_t(firsts.size());
}
std::set<std::pair<uint32_t, uint32_t>> brute_spans(const OracleDoc& d, const Query& q) {
  std::set<std::pair<uint32_t, uint32_t>> o;
  if (q.kind == Query::SpanTerm) for (uint32_t p : positions(d, q.field, q.text)) o.insert({p, p + 1});
  if (q.kind == Query::SpanOr) for (auto& k : q.kids) for (auto& s : brute_spans(d, *k)) o.insert(s);
  if (q.kind == Query::SpanFirst) for (auto& s : brute_spans(d, *q.kids[0])) if (s.second <= uint32_t(q.n)) o.insert(s);
  if (q.kind == Query::SpanNot) {
    auto b = brute_spans(d, *q.kids[1]);
    for (auto& s : brute_spans(d, *q.kids[0])) {
      bool over = false;
      for (uint32_t p = s.first; p < s.second; p++) for (auto& x : b) over |= p >= x.first && p < x.second;
      if (!over) o.insert(s);
    }
  }
  if (q.kind == Query::SpanNear) {
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> l;
    for (auto& k : q.kids) { auto s = brute_spans(d, *k); l.emplace_back(s.begin(), s.end()); }
    std::vector<std::pair<uint32_t, uint32_t>> pick;
    std::function<void()> go = [&] {
      size_t i = pick.size();
      if (i == l.size()) {
        auto v = pick;
        std::sort(v.begin(), v.end());
        if (q.flag && v != pick) return;
        uint32_t cover = 0;
        for (size_t k = 0; k < v.size(); k++) {
          cover += v[k].second - v[k].first;
          if (k && v[k].first < v[k - 1].second) return;
        }
        uint32_t a = v.front().first, b = v.back().second;
        if (b - a - cover <= uint32_t(q.n)) o.insert({a, b});
        return;
      }
      for (auto& s : l[i]) { pick.push_back(s); go(); pick.pop_back(); }
    };
    go();
  }
  return o;
}
}  // namespace

std::optional<double> Oracle::eval(const Query& q, const OracleDoc& d, double boost) {
  boost *= q.boost;
  auto yes = [&](bool m) { return m ? std::optional<double>(boost) : std::nullopt; };
  auto any_term = [&](auto pred) {
    for (auto& t : terms_of(d, q.field)) if (pred(t)) return true;
    return false;
  };
  switch (q.kind) {
    case Query::None: return std::nullopt;
    case Query::All: return boost;
    case Query::Term: {
      if (!contains(d, q.field, q.text)) return std::nullopt;
      auto p = positions(d, q.field, q.text);
      return term(q.field, q.text, p.empty() ? 1 : double(p.size()), d, boost);
    }
    case Query::Phrase: {
      uint32_t f = brute_phrase(d, q);
      if (!f) return std::nullopt;
      double s = 0;
      for (auto& t : q.terms) s += term(q.field, t, f, d, boost);
      return s;
    }
    case Query::Prefix: return yes(any_term([&](const std::string& t) { return t.compare(0, q.text.size(), q.text) == 0; }));
    case Query::Wildcard: case Query::Regex: return yes(any_term([&](const std::string& t) { return regex_oracle(q.tree, utf8_decode(t)); }));
    case Query::TermRange:
      return yes(any_term([&](const std::string& t) {
        return (q.inc_lo ? t >= q.tlo : t > q.tlo) && (q.thi.empty() || (q.inc_hi ? t <= q.thi : t < q.thi));
      }));
    case Query::Fuzzy: {
      auto base = utf8_decode(q.text);
      std::vector<std::pair<int, std::string>> c;
      for (auto& t : vocab_[q.field]) { int e = osa_distance(base, utf8_decode(t)); if (e <= q.n) c.push_back({e, t}); }
      std::sort(c.begin(), c.end());
      if (c.size() > 50) c.resize(50);
      double s = 0;
      bool hit = false;
      for (auto& [e, t] : c)
        if (contains(d, q.field, t)) {
          hit = true;
          auto p = positions(d, q.field, t);
          s += term(q.field, t, p.empty() ? 1 : double(p.size()), d, boost * (1 - e / double(1 + std::max(base.size(), utf8_decode(t).size()))));
        }
      return hit ? std::optional(s) : std::nullopt;
    }
    case Query::NumRange: {
      auto it = d.num.find(q.field);
      return yes(it != d.num.end() && (q.inc_lo ? it->second >= q.lo : it->second > q.lo) && (q.inc_hi ? it->second <= q.hi : it->second < q.hi));
    }
    case Query::GeoDist: {
      auto it = d.geo.find(q.field);
      return yes(it != d.geo.end() && haversine_km(q.lo, q.hi, it->second.first, it->second.second) <= q.a);
    }
    case Query::GeoBox: {
      auto it = d.geo.find(q.field);
      if (it == d.geo.end()) return std::nullopt;
      uint32_t la = geo_encode(it->second.first, 90), lo = geo_encode(it->second.second, 180);
      return yes(la >= geo_encode(q.lo, 90) && la <= geo_encode(q.hi, 90) && lo >= geo_encode(q.a, 180) && lo <= geo_encode(q.b, 180));
    }
    case Query::Exists: return yes(!terms_of(d, q.field).empty() || d.num.count(q.field) || d.geo.count(q.field) || d.vec.count(q.field));
    case Query::Bool: {
      double s = 0;
      int should = 0;
      bool required = false;
      for (size_t i = 0; i < q.kids.size(); i++) {
        auto x = eval(*q.kids[i], d, boost);
        if (q.occ[i] == Occur::Not) { if (x) return std::nullopt; continue; }
        if (q.occ[i] == Occur::Should) { if (x) { should++; s += *x; } continue; }
        required = true;
        if (!x) return std::nullopt;
        if (q.occ[i] == Occur::Must) s += *x;
      }
      return should >= std::max(q.n, required ? 0 : 1) ? std::optional(s) : std::nullopt;
    }
    case Query::Const: return eval(*q.kids[0], d, 1) ? std::optional(boost * q.lo) : std::nullopt;
    case Query::Func: {
      auto x = eval(*q.kids[0], d, boost);
      auto it = d.num.find(q.field);
      if (!x || it == d.num.end()) return x;
      if (q.text == "log1p") return *x * std::log1p(std::max(0.0, it->second));
      double z = (it->second - q.a) / q.b;
      return *x * std::exp(-0.5 * z * z);
    }
    case Query::DisMax: {
      double m = 0, sum = 0;
      bool hit = false;
      for (auto& k : q.kids) if (auto x = eval(*k, d, boost)) { hit = true; m = std::max(m, *x); sum += *x; }
      return hit ? std::optional(m + q.a * (sum - m)) : std::nullopt;
    }
    case Query::SpanTerm: case Query::SpanNear: case Query::SpanFirst: case Query::SpanNot: case Query::SpanOr: {
      auto sp = brute_spans(d, q);
      if (sp.empty()) return std::nullopt;
      std::vector<std::pair<std::string, std::string>> ts;
      span_terms(q, ts);
      double s = 0;
      for (auto& [f, t] : ts) if (contains(d, f, t)) s += term(f, t, double(sp.size()), d, boost);
      return s;
    }
    case Query::Knn: {
      std::vector<std::pair<float, uint32_t>> c;
      for (auto& x : docs_)
        if (auto it = x.vec.find(q.field); x.live && it != x.vec.end()) c.push_back({l2(q.vec.data(), it->second.data(), q.vec.size()), x.doc});
      std::sort(c.begin(), c.end());
      for (size_t i = 0; i < std::min(c.size(), size_t(q.n)); i++) if (c[i].second == d.doc) return boost * (1 / (1 + double(c[i].first)));
      return std::nullopt;
    }
    case Query::HasChild: case Query::HasParent: {
      std::optional<double> best;
      for (auto& x : docs_) {
        if (!x.live) continue;
        const OracleDoc& child = q.kind == Query::HasChild ? x : d;
        const OracleDoc& parent = q.kind == Query::HasChild ? d : x;
        auto p = child.keys.find("parent");
        if (p == child.keys.end() || p->second[0] != parent.id) continue;
        if (auto s = eval(*q.kids[0], x, 1)) best = std::max(best.value_or(0), boost * *s);
      }
      return best;
    }
    case Query::Substring: {
      auto it = d.text.find(q.field);
      return yes(it != d.text.end() && it->second.find(q.text) != std::string::npos);
    }
    case Query::Grep: {
      auto it = d.text.find(q.field);
      if (it == d.text.end()) return std::nullopt;
      RegexAutomaton a(q.tree);
      auto cps = utf8_decode(it->second);
      for (size_t i = 0; i <= cps.size(); i++) {
        int st = 0;
        if (a.accept(0)) return boost;
        for (size_t j = i; j < cps.size() && (st = a.step(st, cps[j])) >= 0; j++) if (a.accept(st)) return boost;
      }
      return std::nullopt;
    }
  }
  return std::nullopt;
}

std::vector<Hit> Oracle::all(const QPtr& q) {
  std::vector<Hit> o;
  for (auto& d : docs_) if (d.live) if (auto s = eval(*q, d, 1)) o.push_back({d.doc, *s});
  return o;
}

std::vector<Hit> Oracle::top(const QPtr& q, size_t k) {
  auto o = all(q);
  std::sort(o.begin(), o.end(), better);
  if (o.size() > k) o.resize(k);
  return o;
}
