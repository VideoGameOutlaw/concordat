#include "rank/combine.hpp"

#include <algorithm>
#include <cmath>

namespace cc {

namespace {
Scored ranked(const std::map<std::string, double>& m) {
  Scored o(m.begin(), m.end());
  std::sort(o.begin(), o.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  return o;
}
std::map<std::string, double> doc_terms(Searcher& s, uint32_t doc, const std::string& field) {
  std::map<std::string, double> m;
  Json j = Json::parse(s.snapshot().source(doc));
  if (const Json* v = j.get(field); v && v->kind == Json::Str)
    for (auto& t : Analyzer(s.snapshot().cfg.analyzer).analyze(v->str)) m[t.term]++;
  return m;
}
}  // namespace

Scored reciprocal_rank_fusion(const std::vector<std::vector<std::string>>& runs, double k) {
  std::map<std::string, double> m;
  for (auto& r : runs) for (size_t i = 0; i < r.size(); i++) m[r[i]] += 1 / (k + double(i + 1));
  return ranked(m);
}

Scored comb_sum(const std::vector<Scored>& runs) {
  std::map<std::string, double> m;
  for (auto& r : runs) {
    if (r.empty()) continue;
    double hi = r.front().second, lo = r.back().second;
    for (auto& [d, s] : r) m[d] += hi > lo ? (s - lo) / (hi - lo) : 1;
  }
  return ranked(m);
}

std::map<std::string, double> rm3_weights(Searcher& s, const std::vector<std::string>& terms, const std::string& field, const std::vector<Hit>& top, size_t expand, double lambda) {
  const double mu = 1000;
  std::vector<double> logp;
  std::vector<std::map<std::string, double>> docs;
  std::vector<double> lens;
  for (auto& h : top) {
    docs.push_back(doc_terms(s, h.doc, field));
    double len = 0, lp = 0;
    for (auto& [t, f] : docs.back()) len += f;
    for (auto& t : terms) {
      TermStats st = s.stats(field, t);
      auto it = docs.back().find(t);
      lp += std::log(((it == docs.back().end() ? 0 : it->second) + mu * (st.cf + 1) / (st.total + 1)) / (len + mu));
    }
    lens.push_back(len);
    logp.push_back(lp);
  }
  double best = logp.empty() ? 0 : *std::max_element(logp.begin(), logp.end()), z = 0;
  for (double x : logp) z += std::exp(x - best);
  std::map<std::string, double> rel;
  for (size_t i = 0; i < docs.size(); i++)
    if (lens[i] > 0) for (auto& [t, f] : docs[i]) rel[t] += std::exp(logp[i] - best) / z * f / lens[i];
  Scored r = ranked(rel);
  if (r.size() > expand) r.resize(expand);
  double sum = 0;
  for (auto& [t, w] : r) sum += w;
  std::map<std::string, double> m;
  for (auto& [t, w] : r) m[t] += (1 - lambda) * w / sum;
  for (auto& t : terms) m[t] += lambda / double(terms.size());
  return m;
}

QPtr rm3(Searcher& s, const std::vector<std::string>& terms, const std::string& field, const std::vector<Hit>& top, size_t expand, double lambda) {
  std::vector<std::pair<Occur, QPtr>> c;
  for (auto& [t, w] : rm3_weights(s, terms, field, top, expand, lambda)) {
    auto q = make_query(Query::Term, field, t);
    q->boost = w;
    c.push_back({Occur::Should, q});
  }
  return c.empty() ? make_query(Query::None) : make_bool(c);
}

std::map<std::string, double> rocchio(const std::map<std::string, double>& q, const std::vector<std::map<std::string, double>>& rel,
                                      const std::vector<std::map<std::string, double>>& non, double alpha, double beta, double gamma) {
  std::map<std::string, double> m;
  for (auto& [t, w] : q) m[t] += alpha * w;
  for (auto& d : rel) for (auto& [t, w] : d) m[t] += beta * w / double(rel.size());
  for (auto& d : non) for (auto& [t, w] : d) m[t] -= gamma * w / double(non.size());
  for (auto it = m.begin(); it != m.end();) it = it->second > 0 ? std::next(it) : m.erase(it);
  return m;
}

std::map<std::string, double> tfidf_vector(Searcher& s, uint32_t doc, const std::string& field) {
  auto m = doc_terms(s, doc, field);
  for (auto& [t, w] : m) {
    TermStats st = s.stats(field, t);
    w *= std::log((st.docs + 1) / (st.df + 0.5));
  }
  return m;
}

double cosine(const std::map<std::string, double>& a, const std::map<std::string, double>& b) {
  double d = 0, x = 0, y = 0;
  for (auto& [t, w] : a) {
    x += w * w;
    if (auto it = b.find(t); it != b.end()) d += w * it->second;
  }
  for (auto& [t, w] : b) y += w * w;
  return x > 0 && y > 0 ? d / std::sqrt(x * y) : 0;
}

std::vector<size_t> mmr(const std::vector<double>& rel, const std::function<double(size_t, size_t)>& sim, size_t k, double lambda) {
  std::vector<size_t> o;
  std::vector<bool> used(rel.size(), false);
  while (o.size() < std::min(k, rel.size())) {
    size_t best = SIZE_MAX;
    double top = 0;
    for (size_t i = 0; i < rel.size(); i++) {
      if (used[i]) continue;
      double near = 0;
      for (size_t j : o) near = std::max(near, sim(i, j));
      double v = lambda * rel[i] - (1 - lambda) * near;
      if (best == SIZE_MAX || v > top) { best = i; top = v; }
    }
    used[best] = true;
    o.push_back(best);
  }
  return o;
}

std::vector<size_t> xquad(const std::vector<double>& rel, const std::vector<std::vector<double>>& aspect, const std::vector<double>& weight, size_t k, double lambda) {
  std::vector<size_t> o;
  std::vector<bool> used(rel.size(), false);
  std::vector<double> uncovered(weight.size(), 1);
  while (o.size() < std::min(k, rel.size())) {
    size_t best = SIZE_MAX;
    double top = 0;
    for (size_t i = 0; i < rel.size(); i++) {
      if (used[i]) continue;
      double d = 0;
      for (size_t a = 0; a < weight.size(); a++) d += weight[a] * aspect[i][a] * uncovered[a];
      double v = (1 - lambda) * rel[i] + lambda * d;
      if (best == SIZE_MAX || v > top) { best = i; top = v; }
    }
    used[best] = true;
    for (size_t a = 0; a < weight.size(); a++) uncovered[a] *= 1 - aspect[best][a];
    o.push_back(best);
  }
  return o;
}

std::vector<double> pagerank(const Graph& g, double d, double tol, int* iterations) {
  size_t n = g.size();
  std::vector<double> r(n, n ? 1 / double(n) : 0), nx(n);
  for (int it = 0; it < 10000; it++) {
    double dangling = 0;
    for (size_t i = 0; i < n; i++) if (g[i].empty()) dangling += r[i];
    std::fill(nx.begin(), nx.end(), (1 - d) / double(n) + d * dangling / double(n));
    for (size_t i = 0; i < n; i++) for (uint32_t j : g[i]) nx[j] += d * r[i] / double(g[i].size());
    double diff = 0;
    for (size_t i = 0; i < n; i++) diff += std::fabs(nx[i] - r[i]);
    r.swap(nx);
    if (iterations) *iterations = it + 1;
    if (diff < tol) break;
  }
  return r;
}

HitsScores hits(const Graph& g, int rounds) {
  size_t n = g.size();
  HitsScores h{std::vector<double>(n, 1), std::vector<double>(n, 1)};
  auto unit = [](std::vector<double>& v) {
    double s = 0;
    for (double x : v) s += x * x;
    if (s > 0) for (double& x : v) x /= std::sqrt(s);
  };
  for (int it = 0; it < rounds; it++) {
    std::fill(h.authority.begin(), h.authority.end(), 0);
    for (size_t i = 0; i < n; i++) for (uint32_t j : g[i]) h.authority[j] += h.hub[i];
    unit(h.authority);
    std::fill(h.hub.begin(), h.hub.end(), 0);
    for (size_t i = 0; i < n; i++) for (uint32_t j : g[i]) h.hub[i] += h.authority[j];
    unit(h.hub);
  }
  return h;
}

}  // namespace cc
