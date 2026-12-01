#include "rank/learn.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "core/rng.hpp"

namespace cc {

namespace {
std::vector<size_t> order_of(const std::vector<double>& s) {
  std::vector<size_t> o(s.size());
  std::iota(o.begin(), o.end(), 0);
  std::stable_sort(o.begin(), o.end(), [&](size_t a, size_t b) { return s[a] > s[b]; });
  return o;
}
double gain(int g) { return std::exp2(g) - 1; }
double discount(size_t rank) { return 1 / std::log2(double(rank) + 2); }
double ideal(const RankQuery& q, size_t k) {
  auto g = q.grade;
  std::sort(g.rbegin(), g.rend());
  double s = 0;
  for (size_t i = 0; i < std::min(k, g.size()); i++) s += gain(g[i]) * discount(i);
  return s;
}
// Calls f(i, j, |delta nDCG|) for every pair with grade_i > grade_j, ranks taken from `s`.
template <class F>
void pairs(const RankQuery& q, const std::vector<double>& s, F f) {
  double best = ideal(q, q.grade.size());
  if (best <= 0) return;
  auto o = order_of(s);
  std::vector<size_t> rank(s.size());
  for (size_t i = 0; i < o.size(); i++) rank[o[i]] = i;
  for (size_t i = 0; i < s.size(); i++)
    for (size_t j = 0; j < s.size(); j++)
      if (q.grade[i] > q.grade[j])
        f(i, j, std::fabs((gain(q.grade[i]) - gain(q.grade[j])) * (discount(rank[i]) - discount(rank[j]))) / best);
}
}  // namespace

double query_ndcg(const RankQuery& q, const std::vector<double>& s, size_t k) {
  double best = ideal(q, k), d = 0;
  if (best <= 0) return 0;
  auto o = order_of(s);
  for (size_t i = 0; i < std::min(k, o.size()); i++) d += gain(q.grade[o[i]]) * discount(i);
  return d / best;
}

Lambda lambda_gradients(const RankQuery& q, const std::vector<double>& s) {
  Lambda l{std::vector<double>(s.size(), 0), std::vector<double>(s.size(), 0)};
  pairs(q, s, [&](size_t i, size_t j, double w) {
    double rho = 1 / (1 + std::exp(s[i] - s[j]));
    l.grad[i] += w * rho;
    l.grad[j] -= w * rho;
    l.hess[i] += w * rho * (1 - rho);
    l.hess[j] += w * rho * (1 - rho);
  });
  return l;
}

double lambda_cost(const RankQuery& q, const std::vector<double>& s, const std::vector<double>& at) {
  double c = 0;
  pairs(q, at, [&](size_t i, size_t j, double w) { c += w * std::log1p(std::exp(-(s[i] - s[j]))); });
  return c;
}

double Tree::predict(const std::vector<double>& x) const {
  size_t n = 0;
  while (nodes[n].feature >= 0) n = size_t(x[size_t(nodes[n].feature)] <= nodes[n].cut ? nodes[n].left : nodes[n].right);
  return nodes[n].value;
}

Tree fit_tree(const std::vector<std::vector<double>>& x, const std::vector<double>& g, const std::vector<double>& h, const GbtConfig& c) {
  struct Leaf { std::vector<size_t> rows; int node; double gain = 0; int feature = -1; double cut = 0; };
  auto part = [&](double sg, double sh) { return sg * sg / (sh + c.l2); };
  auto best_split = [&](Leaf& l) {
    double tg = 0, th = 0;
    for (size_t r : l.rows) { tg += g[r]; th += h[r]; }
    l.gain = 0;
    l.feature = -1;
    for (size_t f = 0; f < x[0].size(); f++) {
      auto rows = l.rows;
      std::sort(rows.begin(), rows.end(), [&](size_t a, size_t b) { return x[a][f] != x[b][f] ? x[a][f] < x[b][f] : a < b; });
      double lg = 0, lh = 0;
      for (size_t i = 0; i + 1 < rows.size(); i++) {
        lg += g[rows[i]];
        lh += h[rows[i]];
        double a = x[rows[i]][f], b = x[rows[i + 1]][f];
        if (a == b || i + 1 < c.min_leaf || rows.size() - i - 1 < c.min_leaf) continue;
        double s = part(lg, lh) + part(tg - lg, th - lh) - part(tg, th);
        double cut = a + (b - a) / 2;
        if (s > l.gain + 1e-12) { l.gain = s; l.feature = int(f); l.cut = cut < b ? cut : a; }
      }
    }
  };
  Tree t;
  std::vector<Leaf> leaves(1);
  leaves[0].rows.resize(x.size());
  std::iota(leaves[0].rows.begin(), leaves[0].rows.end(), 0);
  leaves[0].node = 0;
  t.nodes.emplace_back();
  best_split(leaves[0]);
  while (int(leaves.size()) < c.leaves) {
    size_t b = 0;
    for (size_t i = 1; i < leaves.size(); i++) if (leaves[i].gain > leaves[b].gain) b = i;
    if (leaves[b].feature < 0) break;
    Leaf p = leaves[b], l, r;
    for (size_t row : p.rows) (x[row][size_t(p.feature)] <= p.cut ? l : r).rows.push_back(row);
    l.node = int(t.nodes.size());
    r.node = l.node + 1;
    t.nodes.resize(t.nodes.size() + 2);
    t.nodes[size_t(p.node)] = {p.feature, p.cut, l.node, r.node, 0};
    best_split(l);
    best_split(r);
    leaves[b] = std::move(l);
    leaves.push_back(std::move(r));
  }
  for (auto& l : leaves) {
    double sg = 0, sh = 0;
    for (size_t r : l.rows) { sg += g[r]; sh += h[r]; }
    t.nodes[size_t(l.node)].value = sg / (sh + c.l2);
  }
  return t;
}

void Lambdamart::train(const RankData& d) {
  std::vector<std::vector<double>> x;
  for (auto& q : d) x.insert(x.end(), q.x.begin(), q.x.end());
  std::vector<double> score(x.size(), 0), g(x.size()), h(x.size());
  for (int t = 0; t < cfg.trees; t++) {
    size_t at = 0;
    for (auto& q : d) {
      std::vector<double> s(score.begin() + std::ptrdiff_t(at), score.begin() + std::ptrdiff_t(at + q.x.size()));
      Lambda l = lambda_gradients(q, s);
      std::copy(l.grad.begin(), l.grad.end(), g.begin() + std::ptrdiff_t(at));
      std::copy(l.hess.begin(), l.hess.end(), h.begin() + std::ptrdiff_t(at));
      at += q.x.size();
    }
    trees.push_back(fit_tree(x, g, h, cfg));
    for (size_t i = 0; i < x.size(); i++) score[i] += cfg.rate * trees.back().predict(x[i]);
    double sum = 0;
    at = 0;
    for (auto& q : d) {
      sum += query_ndcg(q, {score.begin() + std::ptrdiff_t(at), score.begin() + std::ptrdiff_t(at + q.x.size())}, 10);
      at += q.x.size();
    }
    history.push_back(sum / double(d.size()));
  }
}

double Lambdamart::predict(const std::vector<double>& x) const {
  double s = 0;
  for (auto& t : trees) s += cfg.rate * t.predict(x);
  return s;
}

double Lambdamart::mean_ndcg(const RankData& d, size_t k) const {
  double sum = 0;
  for (auto& q : d) {
    std::vector<double> s;
    for (auto& r : q.x) s.push_back(predict(r));
    sum += query_ndcg(q, s, k);
  }
  return d.empty() ? 0 : sum / double(d.size());
}

void Lambdamart::encode(ByteWriter& w) const {
  w.f64(cfg.rate);
  w.varint(trees.size());
  for (auto& t : trees) {
    w.varint(t.nodes.size());
    for (auto& n : t.nodes) {
      w.zigzag(n.feature);
      w.f64(n.cut);
      w.varint(uint64_t(n.left));
      w.varint(uint64_t(n.right));
      w.f64(n.value);
    }
  }
}

Lambdamart Lambdamart::decode(ByteReader& r) {
  Lambdamart m;
  m.cfg.rate = r.f64();
  size_t n = r.count();
  m.cfg.trees = int(n);
  for (size_t i = 0; i < n; i++) {
    Tree t;
    size_t k = r.count(19);
    if (!k) throw FormatError("empty tree");
    for (size_t j = 0; j < k; j++) {
      Tree::Node x;
      x.feature = int(r.zigzag());
      x.cut = r.f64();
      x.left = int(r.varint32());
      x.right = int(r.varint32());
      x.value = r.f64();
      if (x.feature >= 0 && (x.left <= int(j) || x.right <= int(j) || x.left >= int(k) || x.right >= int(k))) throw FormatError("tree links");
      t.nodes.push_back(x);
    }
    m.trees.push_back(t);
  }
  return m;
}

double linear_ndcg(const RankData& d, const std::vector<double>& w, size_t k) {
  double sum = 0;
  for (auto& q : d) {
    std::vector<double> s;
    for (auto& r : q.x) s.push_back(std::inner_product(r.begin(), r.end(), w.begin(), 0.0));
    sum += query_ndcg(q, s, k);
  }
  return d.empty() ? 0 : sum / double(d.size());
}

std::vector<double> train_pairwise(const RankData& d, int epochs, double rate, double l2, uint64_t seed) {
  std::vector<double> w(d[0].x[0].size(), 0);
  Rng r(seed);
  for (int e = 0; e < epochs; e++)
    for (size_t step = 0; step < d.size(); step++) {
      auto& q = d[size_t(r.below(d.size()))];
      for (size_t t = 0; t < q.x.size(); t++) {
        size_t i = size_t(r.below(q.x.size())), j = size_t(r.below(q.x.size()));
        if (q.grade[i] <= q.grade[j]) continue;
        double z = 0;
        for (size_t f = 0; f < w.size(); f++) z += w[f] * (q.x[i][f] - q.x[j][f]);
        double p = 1 / (1 + std::exp(z));
        for (size_t f = 0; f < w.size(); f++) w[f] += rate * (p * (q.x[i][f] - q.x[j][f]) - l2 * w[f]);
      }
    }
  return w;
}

std::vector<double> coordinate_ascent(const RankData& d, size_t k, int restarts, uint64_t seed) {
  size_t n = d[0].x[0].size();
  std::vector<double> best(n, 1 / double(n));
  double top = linear_ndcg(d, best, k);
  Rng r(seed);
  for (int s = 0; s < restarts; s++) {
    std::vector<double> w(n, 1 / double(n));
    if (s) for (auto& v : w) v = r.unit();
    double cur = linear_ndcg(d, w, k);
    for (bool moved = true; moved;) {
      moved = false;
      for (size_t f = 0; f < n; f++)
        for (double step : {0.05, 0.2, 0.8, 3.0})
          for (double sign : {1.0, -1.0}) {
            auto t = w;
            t[f] += sign * step * std::max(0.1, std::fabs(w[f]));
            double v = linear_ndcg(d, t, k);
            if (v > cur + 1e-9) { w = t; cur = v; moved = true; }
          }
    }
    if (cur > top) { top = cur; best = w; }
  }
  return best;
}

}  // namespace cc
