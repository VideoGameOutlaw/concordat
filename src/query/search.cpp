#include <algorithm>
#include <cmath>

#include "query/search.hpp"
#include "text/unicode.hpp"

namespace cc {

namespace {
// Bounds are sums taken in a different order from the scores they bound, so they get slack for rounding.
bool cannot_enter(double bound, double threshold) { return bound * (1 + 1e-9) <= threshold; }
}  // namespace

std::optional<Algo> algo_named(const std::string& s) {
  const char* n[] = {"exhaustive", "taat", "maxscore", "wand", "bmw"};
  for (int i = 0; i < 5; i++) if (s == n[i]) return Algo(i);
  return std::nullopt;
}

void each_term(const Query& q, const Fst& fst, const Fst::Visit& f) {
  if (q.kind == Query::Prefix) {
    std::string hi = q.text;
    while (!hi.empty() && uint8_t(hi.back()) == 0xFF) hi.pop_back();
    if (!hi.empty()) hi.back() = char(uint8_t(hi.back()) + 1);
    fst.each(f, q.text, hi);
  } else if (q.kind == Query::TermRange) {
    fst.each([&](const std::string& t, uint64_t o) {
      if (t == q.tlo && !q.inc_lo) return true;
      if (!q.thi.empty() && (t > q.thi || (t == q.thi && !q.inc_hi))) return false;
      return f(t, o);
    }, q.tlo);
  } else {
    RegexAutomaton a(q.tree);
    fst.intersect(a, f);
  }
}

Searcher::Searcher(SnapshotPtr s, SearchOptions o, std::vector<SnapshotPtr> corpus) : snap_(std::move(s)), opt_(o), corpus_(std::move(corpus)) {
  if (corpus_.empty()) corpus_ = {snap_};
}

TermStats Searcher::stats(const std::string& field, const std::string& term) {
  auto [it, fresh] = cache_.emplace(std::pair{field, term}, TermStats{});
  if (!fresh) return it->second;
  TermStats t;
  double with = 0;
  for (auto& s : corpus_)
    for (auto& v : s->segs) {
      t.docs += v.seg->docs();
      int f = v.seg->field(field);
      if (f < 0) continue;
      if (auto p = v.seg->postings(size_t(f), term)) {
        t.df += p->df;
        t.cf += double(p->cf);
      }
      t.total += double(v.seg->total_length(size_t(f)));
      with += v.seg->docs_with(size_t(f));
    }
  t.avg_len = with > 0 ? t.total / with : 1;
  return it->second = t;
}

Similarity Searcher::sim(const std::string& f, const std::string& t, double boost) { return Similarity(opt_.sim, stats(f, t), boost); }

std::vector<std::string> Searcher::expand(const Query& q) {
  std::set<std::string> o;
  for (auto& s : corpus_)
    for (auto& v : s->segs) {
      int f = v.seg->field(q.field);
      if (f < 0) continue;
      FieldType t = v.seg->fields()[size_t(f)].type;
      if (t != FieldType::Text && t != FieldType::Keyword) continue;
      auto add = [&](const std::string& w, uint64_t) { o.insert(w); return true; };
      if (q.kind == Query::Fuzzy) {
        LevAutomaton a(utf8_decode(q.text), q.n, true);
        v.seg->terms(size_t(f)).intersect(a, add);
      } else each_term(q, v.seg->terms(size_t(f)), add);
    }
  return {o.begin(), o.end()};
}

QPtr Searcher::rewrite(const QPtr& q) {
  auto r = std::make_shared<Query>(*q);
  if (q->kind == Query::Fuzzy) {
    std::vector<std::pair<int, std::string>> c;
    auto base = utf8_decode(q->text);
    for (auto& t : expand(*q)) c.push_back({osa_distance(base, utf8_decode(t)), t});
    std::sort(c.begin(), c.end());
    if (c.size() > 50) c.resize(50);
    if (c.empty()) return make_query(Query::None);
    std::vector<std::pair<Occur, QPtr>> k;
    for (auto& [d, t] : c) {
      auto x = make_query(Query::Term, q->field, t);
      x->boost = 1 - d / double(1 + std::max(base.size(), utf8_decode(t).size()));
      k.push_back({Occur::Should, x});
    }
    auto b = make_bool(k);
    b->boost = q->boost;
    return b;
  }
  for (auto& k : r->kids) k = rewrite(k);
  return r;
}

std::map<std::string, double> Searcher::join(const Query& q) {
  std::map<std::string, double> m;
  for (auto& s : corpus_) {
    SearchOptions o = opt_;
    o.after.reset();
    Searcher in(s, o, corpus_);
    for (auto& h : in.all(q.kids[0])) {
      auto put = [&](const std::string& id) {
        auto [it, fresh] = m.emplace(id, h.score);
        if (!fresh) it->second = std::max(it->second, h.score);
      };
      if (q.kind == Query::HasParent) { put(s->id(h.doc)); continue; }
      auto [v, d] = s->locate(h.doc);
      int f = v->seg->field("parent");
      if (f < 0) continue;
      auto& k = v->seg->keywords(size_t(f));
      for (uint32_t ord : k.get(d)) put(k.dict[ord]);
    }
  }
  return m;
}

QPtr Searcher::prepare(const QPtr& q) {
  QPtr r = rewrite(q);
  if (opt_.optimize) r = optimize(r);
  std::function<void(const Query&)> visit = [&](const Query& n) {
    if (n.kind == Query::HasChild || n.kind == Query::HasParent) { joins_[&n] = join(n); return; }
    if (n.kind == Query::Knn) {
      struct Cand { float dist; uint64_t seq; uint32_t doc; bool mine; };
      std::vector<Cand> c;
      for (auto& s : corpus_)
        for (auto& v : s->segs) {
          int f = v.seg->field(n.field);
          const Hnsw* h = f < 0 ? nullptr : v.seg->hnsw(size_t(f));
          if (!h || h->dim() != n.vec.size()) continue;
          auto& docs = v.seg->vector_docs(size_t(f));
          std::vector<Neighbor> nb;
          auto live = [&](uint32_t i) { return v.live(docs[i]); };
          if (h->size() <= 1000) {  // small segments are scanned: exact, and about as fast as walking the graph
            for (uint32_t i = 0; i < h->size(); i++) if (live(i)) nb.push_back({l2(n.vec.data(), h->vec(i), h->dim()), i});
          } else {
            size_t ef = std::max<size_t>(size_t(n.n) * 2, 100);
            if (v.dead) ef = std::min(h->size(), ef * 2);
            nb = h->search(n.vec.data(), size_t(n.n), ef, live);
          }
          for (auto& [dist, i] : nb) c.push_back({dist, v.seg->seq(docs[i]), v.base + docs[i], s == snap_});
        }
      std::sort(c.begin(), c.end(), [](auto& a, auto& b) { return a.dist != b.dist ? a.dist < b.dist : a.seq < b.seq; });
      if (c.size() > size_t(n.n)) c.resize(size_t(n.n));
      auto& m = near_[&n];
      for (auto& x : c) if (x.mine) m[x.doc] = 1 / (1 + double(x.dist));
      return;
    }
    for (auto& k : n.kids) visit(*k);
  };
  visit(*r);
  keep_.push_back(r);
  return r;
}

bool Searcher::accept(uint32_t global, double score, TopK& top) const {
  if (opt_.after && !better(*opt_.after, {global, score})) return false;
  top.push({global, score});
  return true;
}

void Searcher::taat(std::vector<ScorerPtr>& s, std::vector<ScorerPtr>& nots, const SegmentView& v, TopK& top, SearchStats* st) {
  std::vector<double> acc(v.seg->docs(), 0);
  std::vector<uint8_t> state(v.seg->docs(), 0);
  for (auto& x : nots) for (; x->doc != kNoDoc; x->next()) state[x->doc] = 2;
  for (auto& x : s)
    for (; x->doc != kNoDoc; x->next()) {
      if (state[x->doc] == 2) continue;
      state[x->doc] = 1;
      acc[x->doc] += x->score();
    }
  for (uint32_t d = 0; d < acc.size(); d++)
    if (state[d] == 1 && v.live(d)) {
      if (st) st->scored++;
      accept(v.base + d, acc[d], top);
    }
}

void Searcher::disjunction(std::vector<ScorerPtr>& s, std::vector<ScorerPtr>& nots, const SegmentView& v, TopK& top, SearchStats* st) {
  size_t n = s.size();
  auto banned = [&](uint32_t d) {
    if (!v.live(d)) return true;
    for (auto& x : nots) {
      if (x->doc < d) x->advance(d);
      if (x->doc == d) return true;
    }
    return false;
  };
  // Every algorithm ends here, so contributions are always added in clause order and scores agree to the last bit.
  auto finish = [&](uint32_t d) {
    if (banned(d)) return;
    double sum = 0;
    for (auto& x : s) if (x->doc == d) sum += x->score();
    if (st) st->scored++;
    accept(v.base + d, sum, top);
  };
  std::vector<double> ub(n);
  for (size_t i = 0; i < n; i++) ub[i] = s[i]->max_score();
  if (opt_.algo == Algo::Exhaustive) {
    for (;;) {
      uint32_t d = kNoDoc;
      for (auto& x : s) d = std::min(d, x->doc);
      if (d == kNoDoc) return;
      finish(d);
      for (auto& x : s) if (x->doc == d) x->next();
    }
  }
  std::vector<size_t> ord(n);
  for (size_t i = 0; i < n; i++) ord[i] = i;
  if (opt_.algo == Algo::MaxScore) {
    std::sort(ord.begin(), ord.end(), [&](size_t a, size_t b) { return ub[a] != ub[b] ? ub[a] < ub[b] : a < b; });
    std::vector<double> pre(n);  // pre[i]: the most the i+1 weakest lists can add
    double sum = 0;
    for (size_t i = 0; i < n; i++) pre[i] = sum += ub[ord[i]];
    size_t first = 0;  // ord[first..] are essential
    for (;;) {
      while (first < n && cannot_enter(pre[first], top.threshold())) first++;
      if (first == n) return;
      uint32_t d = kNoDoc;
      for (size_t i = first; i < n; i++) d = std::min(d, s[ord[i]]->doc);
      if (d == kNoDoc) return;
      double part = 0;
      for (size_t i = first; i < n; i++) if (s[ord[i]]->doc == d) part += s[ord[i]]->score();
      bool alive = true;
      for (size_t i = first; i-- > 0;) {
        if (cannot_enter(part + pre[i], top.threshold())) { alive = false; break; }
        Scorer& x = *s[ord[i]];
        if (x.doc < d) x.advance(d);
        if (x.doc == d) part += x.score();
      }
      if (alive) finish(d);
      for (auto& x : s) if (x->doc == d) x->next();
    }
  }
  bool blocks = opt_.algo == Algo::BlockMaxWand;
  for (;;) {
    // Insertion sort: after the first round the order is nearly right.
    for (size_t i = 1; i < n; i++)
      for (size_t j = i; j && s[ord[j]]->doc < s[ord[j - 1]]->doc; j--) std::swap(ord[j], ord[j - 1]);
    double th = top.threshold(), sum = 0;
    size_t p = 0;
    for (; p < n; p++) {
      if (s[ord[p]]->doc == kNoDoc) return;
      sum += ub[ord[p]];
      if (!cannot_enter(sum, th)) break;
    }
    if (p == n) return;
    uint32_t d = s[ord[p]]->doc;
    while (p + 1 < n && s[ord[p + 1]]->doc == d) p++;
    if (blocks) {
      double bm = 0;
      uint32_t end = kNoDoc;
      for (size_t i = 0; i <= p; i++) {
        uint32_t e;
        bm += s[ord[i]]->block_max(d, e);
        end = std::min(end, e);
      }
      if (cannot_enter(bm, th)) {
        // Nothing up to the nearest block end (or the next list's document) can enter.
        uint32_t to = end == kNoDoc ? kNoDoc : end + 1;
        if (p + 1 < n) to = std::min(to, s[ord[p + 1]]->doc);
        for (size_t i = 0; i <= p; i++) if (s[ord[i]]->doc < to) s[ord[i]]->advance(to);
        continue;
      }
    }
    if (s[ord[0]]->doc == d) {
      finish(d);
      for (size_t i = 0; i <= p; i++) if (s[ord[i]]->doc == d) s[ord[i]]->next();
    } else {
      for (size_t i = 0; i <= p && s[ord[i]]->doc < d; i++) s[ord[i]]->advance(d);
    }
  }
}

void Searcher::run(const Query& q, const SegmentView& v, TopK& top, SearchStats* st) {
  bool disj = q.kind == Query::Bool && q.n <= 1 && std::all_of(q.occ.begin(), q.occ.end(), [](Occur o) { return o == Occur::Should || o == Occur::Not; });
  if (disj) {
    std::vector<ScorerPtr> s, nots;
    for (size_t i = 0; i < q.kids.size(); i++) (q.occ[i] == Occur::Not ? nots : s).push_back(scorer(*q.kids[i], v, q.boost));
    if (opt_.algo == Algo::TermAtATime) taat(s, nots, v, top, st);
    else disjunction(s, nots, v, top, st);
    if (st) {
      for (auto& x : s) x->add_stats(*st);
      for (auto& x : nots) x->add_stats(*st);
    }
    return;
  }
  auto s = scorer(q, v);
  bool skip = opt_.algo != Algo::Exhaustive && opt_.algo != Algo::TermAtATime;
  uint32_t checked = 0;
  bool have = false;
  double bm = 0;
  while (s->doc != kNoDoc) {
    if (skip && top.threshold() >= 0) {
      if (!have || s->doc > checked) {
        bm = s->block_max(s->doc, checked);
        have = true;
      }
      if (cannot_enter(bm, top.threshold())) {
        if (checked == kNoDoc) break;
        s->advance(checked + 1);
        continue;
      }
    }
    if (v.live(s->doc)) {
      if (st) st->scored++;
      accept(v.base + s->doc, s->score(), top);
    }
    s->next();
  }
  if (st) s->add_stats(*st);
}

std::vector<Hit> Searcher::search(const QPtr& q, size_t k, SearchStats* st) {
  QPtr r = prepare(q);
  TopK top(k);
  if (k) for (auto& v : snap_->segs) run(*r, v, top, st);
  return top.sorted();
}

std::vector<Hit> Searcher::all(const QPtr& q) {
  QPtr r = prepare(q);
  std::vector<Hit> o;
  for (auto& v : snap_->segs) {
    auto s = scorer(*r, v);
    for (; s->doc != kNoDoc; s->next())
      if (v.live(s->doc)) o.push_back({v.base + s->doc, s->score()});
  }
  return o;
}

size_t Searcher::count(const QPtr& q) {
  QPtr r = prepare(q);
  size_t n = 0;
  for (auto& v : snap_->segs) {
    auto s = scorer(*r, v);
    for (; s->doc != kNoDoc; s->next()) n += v.live(s->doc);
  }
  return n;
}

Json Searcher::explain(const QPtr& q, uint32_t doc) {
  QPtr r = prepare(q);
  auto [v, local] = snap_->locate(doc);
  std::function<Json(const Query&, double)> go = [&, view = v, d = local](const Query& n, double boost) {
    auto s = scorer(n, *view, boost);
    if (s->doc < d) s->advance(d);
    Json j = Json::object();
    bool hit = s->doc == d;
    j.set("node", to_string(n)).set("match", hit);
    if (!hit) return j;
    j.set("score", s->score());
    double b = boost * n.boost;
    auto term = [&](const std::string& f, const std::string& t) {
      int fi = view->seg->field(f);
      auto p = view->seg->postings(size_t(fi), t);
      double fr = p && p->advance(d) == d ? p->freq() : 0;
      double len = view->seg->fields()[size_t(fi)].type == FieldType::Text ? view->seg->length(size_t(fi), d) : 1;
      j.set("detail", sim(f, t, b).describe(fr, len));
    };
    if (n.kind == Query::Term) term(n.field, n.text);
    if (!n.kids.empty() && n.kind != Query::HasChild && n.kind != Query::HasParent && !is_span(n)) {
      Json k = Json::array();
      for (size_t i = 0; i < n.kids.size(); i++) {
        Json c = go(*n.kids[i], n.kind == Query::Const ? 1 : b);
        if (n.kind == Query::Bool) {
          const char* names[] = {"must", "should", "must_not", "filter"};
          c.set("occur", names[int(n.occ[i])]);
        }
        k.push(c);
      }
      j.set("clauses", k);
    }
    return j;
  };
  return go(*r, 1);
}

}  // namespace cc
