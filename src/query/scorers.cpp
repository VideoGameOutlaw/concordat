// Scorers: one per query node, built for one segment.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

#include "query/search.hpp"
#include "text/unicode.hpp"

namespace cc {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

struct TermScorer : Scorer {
  Postings p;
  Similarity sim;
  const Segment* seg;
  size_t field;
  double whole, cached = 0;
  size_t cached_block = SIZE_MAX;
  TermScorer(Postings q, Similarity s, const Segment* g, size_t f) : p(std::move(q)), sim(s), seg(g), field(f), whole(sim.bound(p.impacts)) { doc = p.next(); }
  void next() override { doc = p.next(); }
  void advance(uint32_t t) override { doc = p.advance(t); }
  double len(uint32_t d) const { return seg->fields()[field].type == FieldType::Text ? seg->length(field, d) : 1; }
  double score() override { return sim.score(p.freq(), len(doc)); }
  size_t cost() const override { return p.df; }
  double max_score() const override { return whole; }
  double block_max(uint32_t t, uint32_t& end) override {
    p.shallow(t);
    end = p.block_last();
    if (end == kNoDoc) return 0;
    if (p.shallow_block() != cached_block) {
      cached_block = p.shallow_block();
      cached = std::min(whole, sim.bound(p.block_impacts()));
    }
    return cached;
  }
  void add_stats(SearchStats& s) const override {
    s.blocks_decoded += p.blocks_decoded;
    s.blocks_total += p.blocks();
  }
};

struct ListScorer : Scorer {
  U32s docs;
  std::vector<double> scores;  // empty: constant
  double constant, top;
  size_t at = 0;
  ListScorer(U32s d, double c) : docs(std::move(d)), constant(c), top(c) { set(); }
  ListScorer(U32s d, std::vector<double> s) : docs(std::move(d)), scores(std::move(s)), constant(0), top(0) {
    for (double x : scores) top = std::max(top, x);
    set();
  }
  void set() { doc = at < docs.size() ? docs[at] : kNoDoc; }
  void next() override { at++; set(); }
  void advance(uint32_t t) override {
    at = size_t(std::lower_bound(docs.begin() + std::ptrdiff_t(at), docs.end(), t) - docs.begin());
    set();
  }
  double score() override { return scores.empty() ? constant : scores[at]; }
  size_t cost() const override { return docs.size(); }
  double max_score() const override { return top; }
};

struct AllScorer : Scorer {
  uint32_t n;
  double v;
  AllScorer(uint32_t docs, double s) : n(docs), v(s) { doc = n ? 0 : kNoDoc; }
  void next() override { advance(doc + 1); }
  void advance(uint32_t t) override { doc = t < n ? t : kNoDoc; }
  double score() override { return v; }
  size_t cost() const override { return n; }
  double max_score() const override { return v; }
};

struct PhraseScorer : Scorer {
  std::vector<TermScorer> t;
  std::vector<uint32_t> offs;
  std::vector<int> same;
  int slop;
  uint32_t freq = 0;
  std::vector<size_t> order, at;
  PhraseScorer(std::vector<TermScorer> ts, const Query& q) : t(std::move(ts)), offs(q.offsets), same(repeat_groups(q.terms)), slop(q.n) {
    for (size_t i = 0; i < t.size(); i++) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return t[a].cost() != t[b].cost() ? t[a].cost() < t[b].cost() : a < b; });
    settle();
  }
  uint32_t sloppy() {
    std::vector<std::vector<uint32_t>> pos(t.size());
    for (size_t i = 0; i < t.size(); i++) {
      size_t n;
      const Pos* q = t[i].p.positions(n);
      for (size_t k = 0; k < n; k++) pos[i].push_back(q[k].pos);
    }
    return phrase_freq(pos, offs, slop, same);
  }
  // With no slop the position of the first term fixes the others: advance them all together.
  uint32_t exact() {
    size_t n0;
    const Pos* first = t[0].p.positions(n0);
    uint32_t count = 0;
    at.assign(t.size(), 0);
    for (size_t k = 0; k < n0; k++) {
      bool all = true;
      for (size_t i = 1; i < t.size() && all; i++) {
        size_t n;
        const Pos* q = t[i].p.positions(n);
        uint64_t need = uint64_t(first[k].pos) + offs[i] - offs[0];
        while (at[i] < n && q[at[i]].pos < need) at[i]++;
        if (at[i] == n) return count;
        all = q[at[i]].pos == need;
      }
      count += all;
    }
    return count;
  }
  void settle() {
    TermScorer& lead = t[order[0]];
    for (;;) {
      if (lead.doc == kNoDoc) { doc = kNoDoc; return; }
      uint32_t want = lead.doc;
      bool ok = true;
      for (size_t k = 1; k < order.size() && ok; k++) {
        TermScorer& x = t[order[k]];
        if (x.doc < want) x.advance(want);
        if (x.doc != want) {
          ok = false;
          if (x.doc == kNoDoc) { doc = kNoDoc; return; }
          lead.advance(x.doc);
        }
      }
      if (!ok) continue;
      freq = slop ? sloppy() : exact();
      if (freq) { doc = want; return; }
      lead.next();
    }
  }
  void next() override { t[order[0]].next(); settle(); }
  void advance(uint32_t x) override { t[order[0]].advance(x); settle(); }
  // Every term is credited with the phrase frequency. That counts first-term positions, so it is at most the first term's
  // frequency; with no slop each position fixes all the others, so it is at most every term's frequency.
  double score() override {
    double s = 0;
    for (auto& x : t) s += x.sim.score(freq, x.len(doc));
    return s;
  }
  size_t cost() const override { return t[order[0]].cost(); }
  double through_first(const Impacts& im) const {
    double s = 0;
    for (auto& x : t) s += x.sim.bound(im);
    return s;
  }
  double max_score() const override {
    double first = through_first(t[0].p.impacts), own = 0;
    for (auto& x : t) own += x.max_score();
    return slop ? first : std::min(first, own);
  }
  double block_max(uint32_t x, uint32_t& end) override {
    t[0].p.shallow(x);
    end = t[0].p.block_last();
    if (end == kNoDoc) return 0;
    double first = through_first(t[0].p.block_impacts()), own = 0;
    if (slop) return first;
    for (auto& y : t) {
      uint32_t e;
      own += y.block_max(x, e);
      end = std::min(end, e);
    }
    return std::min(first, own);
  }
  void add_stats(SearchStats& s) const override { for (auto& x : t) x.add_stats(s); }
};

struct BoolScorer : Scorer {
  std::vector<std::pair<Occur, ScorerPtr>> c;
  std::vector<Scorer*> req, nots, opt;
  size_t need;
  BoolScorer(std::vector<std::pair<Occur, ScorerPtr>> cl, int min_should) : c(std::move(cl)) {
    for (auto& [o, s] : c) (o == Occur::Not ? nots : o == Occur::Should ? opt : req).push_back(s.get());
    std::stable_sort(req.begin(), req.end(), [](Scorer* a, Scorer* b) { return a->cost() < b->cost(); });
    need = size_t(std::max(min_should, req.empty() ? 1 : 0));
    doc = 0;
    if (need > opt.size()) doc = kNoDoc;
    else if (req.empty()) seek_opt(0);
    else settle();
  }
  bool verify(uint32_t d) {
    for (auto* n : nots) {
      if (n->doc < d) n->advance(d);
      if (n->doc == d) return false;
    }
    if (!need) return true;
    size_t k = 0;
    for (auto* s : opt) {
      if (s->doc < d) s->advance(d);
      k += s->doc == d;
    }
    return k >= need;
  }
  void seek_opt(uint32_t from) {
    for (;;) {
      uint32_t d = kNoDoc;
      for (auto* s : opt) {
        if (s->doc < from) s->advance(from);
        d = std::min(d, s->doc);
      }
      if (d == kNoDoc || verify(d)) { doc = d; return; }
      from = d + 1;
    }
  }
  void settle() {
    Scorer& lead = *req[0];
    for (;;) {
      uint32_t d = lead.doc;
      if (d == kNoDoc) { doc = kNoDoc; return; }
      bool ok = true;
      for (size_t i = 1; i < req.size() && ok; i++) {
        if (req[i]->doc < d) req[i]->advance(d);
        if (req[i]->doc != d) {
          ok = false;
          if (req[i]->doc == kNoDoc) { doc = kNoDoc; return; }
          lead.advance(req[i]->doc);
        }
      }
      if (!ok) continue;
      if (verify(d)) { doc = d; return; }
      lead.next();
    }
  }
  void next() override {
    if (req.empty()) { seek_opt(doc + 1); return; }
    req[0]->next();
    settle();
  }
  void advance(uint32_t t) override {
    if (req.empty()) { seek_opt(t); return; }
    if (req[0]->doc < t) req[0]->advance(t);
    settle();
  }
  double score() override {
    double s = 0;
    for (auto& [o, x] : c) {
      if (o == Occur::Must) s += x->score();
      if (o == Occur::Should) {
        if (x->doc < doc) x->advance(doc);
        if (x->doc == doc) s += x->score();
      }
    }
    return s;
  }
  size_t cost() const override {
    if (!req.empty()) return req[0]->cost();
    size_t n = 0;
    for (auto* s : opt) n += s->cost();
    return n;
  }
  double max_score() const override {
    double s = 0;
    for (auto& [o, x] : c) if (o == Occur::Must || o == Occur::Should) s += x->max_score();
    return s;
  }
  double block_max(uint32_t t, uint32_t& end) override {
    double s = 0;
    end = kNoDoc;
    for (auto& [o, x] : c) {
      if (o != Occur::Must && o != Occur::Should) continue;
      uint32_t e;
      s += x->block_max(t, e);
      end = std::min(end, e);
    }
    return s;
  }
  void add_stats(SearchStats& st) const override { for (auto& [o, x] : c) x->add_stats(st); }
};

struct DisMaxScorer : Scorer {
  std::vector<ScorerPtr> c;
  double tie;
  DisMaxScorer(std::vector<ScorerPtr> k, double t) : c(std::move(k)), tie(t) { set(); }
  void set() {
    doc = kNoDoc;
    for (auto& x : c) doc = std::min(doc, x->doc);
  }
  void next() override { advance(doc + 1); }
  void advance(uint32_t t) override {
    for (auto& x : c) if (x->doc < t) x->advance(t);
    set();
  }
  double score() override {
    double m = 0, sum = 0;
    for (auto& x : c)
      if (x->doc == doc) {
        double s = x->score();
        m = std::max(m, s);
        sum += s;
      }
    return m + tie * (sum - m);
  }
  size_t cost() const override { size_t n = 0; for (auto& x : c) n += x->cost(); return n; }
  double max_score() const override {
    double m = 0, sum = 0;
    for (auto& x : c) { m = std::max(m, x->max_score()); sum += x->max_score(); }
    return std::isinf(m) ? kInf : (m + tie * (sum - m)) * (1 + 1e-12);
  }
  void add_stats(SearchStats& s) const override { for (auto& x : c) x->add_stats(s); }
};

struct ConstScorer : Scorer {
  ScorerPtr in;
  double v;
  ConstScorer(ScorerPtr s, double x) : in(std::move(s)), v(x) { doc = in->doc; }
  void next() override { in->next(); doc = in->doc; }
  void advance(uint32_t t) override { in->advance(t); doc = in->doc; }
  double score() override { return v; }
  size_t cost() const override { return in->cost(); }
  double max_score() const override { return v; }
  void add_stats(SearchStats& s) const override { in->add_stats(s); }
};

struct FuncScorer : Scorer {
  ScorerPtr in;
  const NumColumn* col;
  bool gauss;
  double origin, scale;
  FuncScorer(ScorerPtr s, const NumColumn* c, const Query& q) : in(std::move(s)), col(c), gauss(q.text == "gauss"), origin(q.a), scale(q.b) { doc = in->doc; }
  void next() override { in->next(); doc = in->doc; }
  void advance(uint32_t t) override { in->advance(t); doc = in->doc; }
  double score() override {
    auto v = col ? col->get(doc) : std::nullopt;
    double s = in->score();
    if (!v) return s;
    if (!gauss) return s * std::log1p(std::max(0.0, *v));
    double z = (*v - origin) / scale;
    return s * std::exp(-0.5 * z * z);
  }
  size_t cost() const override { return in->cost(); }
  // A Gaussian factor is at most one, so the inner bound still holds; log1p is unbounded.
  double max_score() const override { return gauss ? in->max_score() : kInf; }
  double block_max(uint32_t t, uint32_t& end) override {
    if (gauss) return in->block_max(t, end);
    end = kNoDoc;
    return kInf;
  }
  void add_stats(SearchStats& s) const override { in->add_stats(s); }
};

void sort_unique(U32s& v) {
  std::sort(v.begin(), v.end());
  v.erase(std::unique(v.begin(), v.end()), v.end());
}

std::string field_text(const Segment& seg, uint32_t d, const std::string& f) {
  Json j = Json::parse(seg.source(d));
  const Json* v = j.get(f);
  return v && v->kind == Json::Str ? v->str : "";
}

U32s gram_docs(const Segment& seg, size_t f, const GramQuery& g) {
  U32s o;
  switch (g.op) {
    case GramQuery::None: return o;
    case GramQuery::All:
      for (uint32_t d = 0; d < seg.docs(); d++) o.push_back(d);
      return o;
    case GramQuery::And: {
      bool first = true;
      auto meet = [&](const U32s& x) {
        if (first) { o = x; first = false; return; }
        U32s t;
        std::set_intersection(o.begin(), o.end(), x.begin(), x.end(), std::back_inserter(t));
        o = std::move(t);
      };
      for (auto& t : g.grams) { meet(seg.gram_docs(f, t)); if (o.empty()) return o; }
      for (auto& k : g.kids) { meet(gram_docs(seg, f, k)); if (o.empty()) return o; }
      return o;
    }
    case GramQuery::Or:
      for (auto& k : g.kids) {
        auto x = gram_docs(seg, f, k);
        o.insert(o.end(), x.begin(), x.end());
      }
      sort_unique(o);
      return o;
  }
  return o;
}

// Documents that could match a span query: exact for terms, a superset for the rest.
U32s span_docs(const Query& q, const Segment& seg) {
  U32s o;
  if (q.kind == Query::SpanTerm) {
    int f = seg.field(q.field);
    if (f < 0) return o;
    if (auto p = seg.postings(size_t(f), q.text))
      for (uint32_t d = p->next(); d != kNoDoc; d = p->next()) o.push_back(d);
    return o;
  }
  if (q.kind == Query::SpanNot || q.kind == Query::SpanFirst) return span_docs(*q.kids[0], seg);
  bool first = true;
  for (auto& k : q.kids) {
    U32s x = span_docs(*k, seg), t;
    if (first) t = x;
    else if (q.kind == Query::SpanOr) std::set_union(o.begin(), o.end(), x.begin(), x.end(), std::back_inserter(t));
    else std::set_intersection(o.begin(), o.end(), x.begin(), x.end(), std::back_inserter(t));
    o = std::move(t);
    first = false;
  }
  return o;
}

}  // namespace

ScorerPtr Searcher::scorer(const Query& q, const SegmentView& v, double boost) {
  boost *= q.boost;
  const Segment& seg = *v.seg;
  auto none = [] { return std::make_unique<ListScorer>(U32s{}, 0.0); };
  int f = q.field.empty() ? -1 : seg.field(q.field);
  size_t fi = size_t(std::max(f, 0));
  auto list = [&](U32s d) { sort_unique(d); return std::make_unique<ListScorer>(std::move(d), boost); };
  auto is = [&](FieldType t) { return f >= 0 && seg.fields()[fi].type == t; };
  auto wordy = [&] { return is(FieldType::Text) || is(FieldType::Keyword); };
  switch (q.kind) {
    case Query::None: return none();
    case Query::All: return std::make_unique<AllScorer>(seg.docs(), boost);
    case Query::Term: {
      if (!wordy()) return none();
      auto p = seg.postings(fi, q.text);
      if (!p) return none();
      return std::make_unique<TermScorer>(std::move(*p), sim(q.field, q.text, boost), &seg, fi);
    }
    case Query::Phrase: {
      if (!is(FieldType::Text)) return none();
      std::vector<TermScorer> t;
      for (auto& w : q.terms) {
        auto p = seg.postings(fi, w);
        if (!p) return none();
        t.emplace_back(std::move(*p), sim(q.field, w, boost), &seg, fi);
      }
      return std::make_unique<PhraseScorer>(std::move(t), q);
    }
    case Query::Prefix: case Query::Wildcard: case Query::Regex: case Query::TermRange: {
      if (!wordy()) return none();
      U32s docs;
      auto take = [&](const std::string&, uint64_t off) {
        Postings p = seg.postings_at(fi, off);
        for (uint32_t d = p.next(); d != kNoDoc; d = p.next()) docs.push_back(d);
        return true;
      };
      each_term(q, seg.terms(fi), take);
      return list(std::move(docs));
    }
    case Query::NumRange: {
      if (!is(FieldType::Number)) return none();
      uint64_t lo = sortable(q.lo), hi = sortable(q.hi);
      if (!q.inc_lo) lo++;
      if (!q.inc_hi) hi--;
      U32s d;
      if (lo <= hi) seg.bkd(fi).range({{{lo, hi}, {0, 0}}}, [&](uint32_t x) { d.push_back(x); });
      return list(std::move(d));
    }
    case Query::GeoBox: {
      if (!is(FieldType::Geo)) return none();
      U32s d;
      seg.bkd(fi).range({{{geo_encode(q.lo, 90), geo_encode(q.hi, 90)}, {geo_encode(q.a, 180), geo_encode(q.b, 180)}}}, [&](uint32_t x) { d.push_back(x); });
      return list(std::move(d));
    }
    case Query::GeoDist: {
      if (!is(FieldType::Geo)) return none();
      U32s d;
      auto test = [&](const BkdPoint& p) { return haversine_km(q.lo, q.hi, geo_decode(uint32_t(p.v[0]), 90), geo_decode(uint32_t(p.v[1]), 180)) <= q.a; };
      // A latitude band is a safe outer bound on the circle; whole cells are never taken without testing.
      double band = q.a / 111.0 + 0.01;
      seg.bkd(fi).query([&](const Bkd::Box& b) {
        return geo_decode(uint32_t(b[0][0]), 90) > q.lo + band || geo_decode(uint32_t(b[0][1]), 90) < q.lo - band ? Bkd::Outside : Bkd::Crosses;
      }, test, [&](uint32_t x) { d.push_back(x); });
      return list(std::move(d));
    }
    case Query::Exists: {
      U32s d;
      if (f < 0) return none();
      if (wordy()) seg.terms(fi).each([&](const std::string&, uint64_t off) {
        Postings p = seg.postings_at(fi, off);
        for (uint32_t x = p.next(); x != kNoDoc; x = p.next()) d.push_back(x);
        return true;
      });
      else if (is(FieldType::Number)) { for (uint32_t x = 0; x < seg.docs(); x++) if (seg.numbers(fi).get(x)) d.push_back(x); }
      else if (is(FieldType::Geo)) { for (uint32_t x = 0; x < seg.docs(); x++) if (seg.geo(fi, x)) d.push_back(x); }
      else d = seg.vector_docs(fi);
      return list(std::move(d));
    }
    case Query::Bool: {
      std::vector<std::pair<Occur, ScorerPtr>> c;
      for (size_t i = 0; i < q.kids.size(); i++) c.emplace_back(q.occ[i], scorer(*q.kids[i], v, boost));
      return std::make_unique<BoolScorer>(std::move(c), q.n);
    }
    case Query::Const: return std::make_unique<ConstScorer>(scorer(*q.kids[0], v, 1), boost * q.lo);
    case Query::Func: return std::make_unique<FuncScorer>(scorer(*q.kids[0], v, boost), is(FieldType::Number) ? &seg.numbers(fi) : nullptr, q);
    case Query::DisMax: {
      std::vector<ScorerPtr> c;
      for (auto& k : q.kids) c.push_back(scorer(*k, v, boost));
      return std::make_unique<DisMaxScorer>(std::move(c), q.a);
    }
    case Query::SpanTerm: case Query::SpanNear: case Query::SpanFirst: case Query::SpanNot: case Query::SpanOr: {
      std::vector<std::pair<std::string, std::string>> terms;
      span_terms(q, terms);
      std::vector<std::optional<TermScorer>> t;
      for (auto& [tf, w] : terms) {
        int x = seg.field(tf);
        auto p = x >= 0 ? seg.postings(size_t(x), w) : std::nullopt;
        if (p) t.emplace_back(TermScorer(std::move(*p), sim(tf, w, boost), &seg, size_t(x)));
        else t.emplace_back();
      }
      U32s docs;
      std::vector<double> scores;
      for (uint32_t d : span_docs(q, seg)) {
        for (auto& x : t) if (x && x->doc < d) x->advance(d);
        SpanList s = spans_of(q, [&](const std::string& w) {
          std::vector<uint32_t> o;
          for (size_t i = 0; i < terms.size(); i++)
            if (terms[i].second == w && t[i] && t[i]->doc == d) {
              size_t n;
              const Pos* p = t[i]->p.positions(n);
              for (size_t k = 0; k < n; k++) o.push_back(p[k].pos);
            }
          return o;
        });
        if (s.empty()) continue;
        double sc = 0;  // every leaf present in the document is credited with the number of spans
        for (auto& x : t) if (x && x->doc == d) sc += x->sim.score(double(s.size()), x->len(d));
        docs.push_back(d);
        scores.push_back(sc);
      }
      if (docs.empty()) return none();
      return std::make_unique<ListScorer>(std::move(docs), std::move(scores));
    }
    case Query::Knn: {
      U32s docs;
      std::vector<double> s;
      for (auto& [d, x] : near_.at(&q))
        if (d >= v.base && d - v.base < seg.docs()) { docs.push_back(d - v.base); s.push_back(boost * x); }
      if (docs.empty()) return none();
      return std::make_unique<ListScorer>(std::move(docs), std::move(s));
    }
    case Query::HasChild: case Query::HasParent: {
      int kf = seg.field(q.kind == Query::HasChild ? "id" : "parent");
      if (kf < 0) return none();
      std::map<uint32_t, double> m;
      for (auto& [id, s] : joins_.at(&q))
        if (auto p = seg.postings(size_t(kf), id))
          for (uint32_t d = p->next(); d != kNoDoc; d = p->next()) {
            auto [it, fresh] = m.emplace(d, boost * s);
            if (!fresh) it->second = std::max(it->second, boost * s);
          }
      if (m.empty()) return none();
      U32s docs;
      std::vector<double> s;
      for (auto& [d, x] : m) { docs.push_back(d); s.push_back(x); }
      return std::make_unique<ListScorer>(std::move(docs), std::move(s));
    }
    case Query::Substring: {
      if (!is(FieldType::Text)) return none();
      U32s d;
      if (const FmIndex* fm = seg.fm(fi)) {
        for (auto& h : fm->locate(q.text)) d.push_back(h.doc);
        return list(std::move(d));
      }
      GramQuery g = seg.has_grams(fi) ? plan_trigrams(regex_literal(utf8_decode(q.text))) : GramQuery{};
      for (uint32_t x : gram_docs(seg, fi, g))
        if (field_text(seg, x, q.field).find(q.text) != std::string::npos) d.push_back(x);
      return list(std::move(d));
    }
    case Query::Grep: {
      if (!is(FieldType::Text)) return none();
      U32s d;
      GramQuery g = seg.has_grams(fi) ? plan_trigrams(q.tree) : GramQuery{};
      RegexAutomaton a(regex_cat({regex_any_star(), q.tree, regex_any_star()}));
      int tf = seg.field(q.field);
      for (uint32_t x : gram_docs(seg, size_t(tf), g)) {
        Json j = Json::parse(seg.source(x));
        const Json* t = j.get(q.field);
        if (t && a.full_match(t->str)) d.push_back(x);
      }
      return list(std::move(d));
    }
    case Query::Fuzzy: throw std::logic_error("fuzzy queries are rewritten before they are scored");
  }
  return none();
}

}  // namespace cc
