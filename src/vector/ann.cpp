#include "vector/ann.hpp"

#include <algorithm>
#include <cmath>
#include <queue>

#include "core/rng.hpp"

namespace cc {

float l2(const float* a, const float* b, size_t d) {
  float s = 0;
  for (size_t i = 0; i < d; i++) {
    float t = a[i] - b[i];
    s += t * t;
  }
  return s;
}

std::vector<Neighbor> exact_knn(const std::vector<float>& x, size_t dim, const float* q, size_t k) {
  std::vector<Neighbor> all;
  for (size_t i = 0; i * dim < x.size(); i++) all.push_back({l2(q, &x[i * dim], dim), uint32_t(i)});
  k = std::min(k, all.size());
  std::partial_sort(all.begin(), all.begin() + std::ptrdiff_t(k), all.end());
  all.resize(k);
  return all;
}

std::vector<Neighbor> Hnsw::layer(const float* q, std::vector<Neighbor> entry, size_t ef, size_t lv, size_t* visited) const {
  std::vector<bool> seen(size(), false);
  std::priority_queue<Neighbor, std::vector<Neighbor>, std::greater<>> todo;
  std::priority_queue<Neighbor> top;
  for (auto& e : entry) {
    seen[e.second] = true;
    todo.push(e);
    top.push(e);
  }
  while (!todo.empty()) {
    Neighbor c = todo.top();
    todo.pop();
    if (top.size() >= ef && c > top.top()) break;
    for (uint32_t n : links_[c.second][lv]) {
      if (seen[n]) continue;
      seen[n] = true;
      Neighbor x{l2(q, vec(n), dim_), n};
      if (visited) ++*visited;
      if (top.size() < ef || x < top.top()) {
        todo.push(x);
        top.push(x);
        if (top.size() > ef) top.pop();
      }
    }
  }
  std::vector<Neighbor> o;
  for (; !top.empty(); top.pop()) o.push_back(top.top());
  std::reverse(o.begin(), o.end());
  return o;
}

// Keep a candidate only if it is closer to the base than to anything already kept, then top up with the nearest rest.
std::vector<uint32_t> Hnsw::choose(std::vector<Neighbor> cand, size_t m) const {
  std::sort(cand.begin(), cand.end());
  std::vector<uint32_t> keep, rest;
  for (auto& [d, id] : cand) {
    if (keep.size() >= m) break;
    bool good = true;
    for (uint32_t k : keep)
      if (l2(vec(id), vec(k), dim_) < d) { good = false; break; }
    (good ? keep : rest).push_back(id);
  }
  for (uint32_t r : rest) if (keep.size() < m) keep.push_back(r);
  return keep;
}

void Hnsw::add(const float* v) {
  uint32_t id = uint32_t(size());
  Rng r(seed_ ^ mix64(id + 1));
  size_t lv = std::min<size_t>(size_t(-std::log(1 - r.unit()) / std::log(double(m_))), 12);
  data_.insert(data_.end(), v, v + dim_);
  level_.push_back(uint8_t(lv));
  links_.emplace_back(lv + 1);
  if (id == 0) return;
  const float* q = vec(id);
  std::vector<Neighbor> ep{{l2(q, vec(entry_), dim_), entry_}};
  size_t top = level_[entry_];
  for (size_t l = top; l > lv; l--) ep = layer(q, {ep[0]}, 1, l, nullptr);
  for (size_t l = std::min(top, lv) + 1; l-- > 0;) {
    auto cand = layer(q, ep, efb_, l, nullptr);
    links_[id][l] = choose(cand, m_);
    size_t cap = l ? m_ : 2 * m_;
    for (uint32_t n : links_[id][l]) {
      auto& ln = links_[n][l];
      ln.push_back(id);
      if (ln.size() > cap) {
        std::vector<Neighbor> c;
        for (uint32_t x : ln) c.push_back({l2(vec(n), vec(x), dim_), x});
        ln = choose(c, cap);
      }
    }
    ep = cand;
  }
  if (lv > top) entry_ = id;
}

std::vector<Neighbor> Hnsw::search(const float* q, size_t k, size_t ef, const std::function<bool(uint32_t)>& allow, size_t* visited) const {
  if (!size()) return {};
  if (visited) *visited = 1;
  std::vector<Neighbor> ep{{l2(q, vec(entry_), dim_), entry_}};
  for (size_t l = level_[entry_]; l > 0; l--) ep = layer(q, {ep[0]}, 1, l, visited);
  auto all = layer(q, ep, std::max(ef, k), 0, visited);
  std::vector<Neighbor> o;
  for (auto& n : all)
    if (o.size() < k && (!allow || allow(n.second))) o.push_back(n);
  return o;
}

void Hnsw::encode(ByteWriter& w) const {
  w.varint(dim_);
  w.varint(m_);
  w.varint(size());
  w.varint(entry_);
  for (float f : data_) w.f32(f);
  for (auto& node : links_) {
    w.varint(node.size());
    for (auto& l : node) {
      w.varint(l.size());
      for (uint32_t x : l) w.varint(x);
    }
  }
}

Hnsw Hnsw::decode(ByteReader& r) {
  size_t dim = r.varint32(), m = r.varint32(), n = r.varint32();
  Hnsw h(dim, m);
  h.entry_ = r.varint32();
  if (!dim || dim > 65536 || m < 2 || (n && h.entry_ >= n) || n > r.left() / (4 * dim)) throw FormatError("hnsw header");
  h.data_.resize(n * dim);
  for (auto& f : h.data_) f = r.f32();
  for (size_t i = 0; i < n; i++) {
    size_t lv = r.count();
    if (!lv || lv > 13) throw FormatError("hnsw level");
    h.level_.push_back(uint8_t(lv - 1));
    auto& node = h.links_.emplace_back(lv);
    for (auto& l : node) {
      l.resize(r.count());
      for (auto& x : l) x = r.varint32();
    }
  }
  for (auto& node : h.links_)
    for (size_t l = 0; l < node.size(); l++)
      for (uint32_t x : node[l])
        if (x >= n || h.level_[x] < l) throw FormatError("hnsw link");
  return h;
}

std::vector<float> kmeans(const std::vector<float>& x, size_t dim, size_t k, int iters, uint64_t seed) {
  size_t n = x.size() / dim;
  Rng r(seed);
  std::vector<float> c;
  std::vector<float> d(n, INFINITY);
  size_t pick = size_t(r.below(n));
  while (c.size() < k * dim) {  // k-means++
    c.insert(c.end(), x.begin() + std::ptrdiff_t(pick * dim), x.begin() + std::ptrdiff_t((pick + 1) * dim));
    double tot = 0;
    for (size_t i = 0; i < n; i++) tot += d[i] = std::min(d[i], l2(&x[i * dim], &c[c.size() - dim], dim));
    double u = r.unit() * tot;
    for (pick = 0; pick + 1 < n && (u -= d[pick]) > 0;) pick++;
  }
  std::vector<uint32_t> asg(n);
  for (int it = 0; it < iters; it++) {
    for (size_t i = 0; i < n; i++) {
      float b = INFINITY;
      for (size_t j = 0; j < k; j++)
        if (float t = l2(&x[i * dim], &c[j * dim], dim); t < b) { b = t; asg[i] = uint32_t(j); }
    }
    std::vector<double> sum(k * dim, 0);
    std::vector<size_t> cnt(k, 0);
    for (size_t i = 0; i < n; i++) {
      cnt[asg[i]]++;
      for (size_t e = 0; e < dim; e++) sum[asg[i] * dim + e] += x[i * dim + e];
    }
    for (size_t j = 0; j < k; j++)
      if (cnt[j]) for (size_t e = 0; e < dim; e++) c[j * dim + e] = float(sum[j * dim + e] / double(cnt[j]));
  }
  return c;
}

void IvfPq::train(const std::vector<float>& x, size_t dim, size_t lists, size_t m, uint64_t seed) {
  size_t n = x.size() / dim;
  dim_ = dim;
  lists_ = std::min(lists, n);
  m_ = m;
  sub_ = dim / m;
  if (sub_ * m != dim) throw std::invalid_argument("dimension must be a multiple of the sub-quantiser count");
  kc_ = std::min<size_t>(256, n);
  coarse_ = kmeans(x, dim, lists_, 8, seed);
  list_of_.assign(n, 0);
  inv_.assign(lists_, {});
  std::vector<float> res(x);
  for (size_t i = 0; i < n; i++) {
    float b = INFINITY;
    for (size_t j = 0; j < lists_; j++)
      if (float t = l2(&x[i * dim], &coarse_[j * dim], dim); t < b) { b = t; list_of_[i] = uint32_t(j); }
    inv_[list_of_[i]].push_back(uint32_t(i));
    for (size_t e = 0; e < dim; e++) res[i * dim + e] -= coarse_[list_of_[i] * dim + e];
  }
  books_.clear();
  codes_.assign(n * m, 0);
  for (size_t s = 0; s < m; s++) {
    std::vector<float> part;
    for (size_t i = 0; i < n; i++) part.insert(part.end(), res.begin() + std::ptrdiff_t(i * dim + s * sub_), res.begin() + std::ptrdiff_t(i * dim + (s + 1) * sub_));
    auto book = kmeans(part, sub_, kc_, 6, seed + s + 1);
    for (size_t i = 0; i < n; i++) {
      float b = INFINITY;
      for (size_t j = 0; j < kc_; j++)
        if (float t = l2(&part[i * sub_], &book[j * sub_], sub_); t < b) { b = t; codes_[i * m + s] = uint8_t(j); }
    }
    books_.insert(books_.end(), book.begin(), book.end());
  }
  err_.resize(n);
  for (size_t i = 0; i < n; i++) {
    auto y = reconstruct(uint32_t(i));
    err_[i] = std::sqrt(l2(&x[i * dim], y.data(), dim));
  }
}

std::vector<float> IvfPq::reconstruct(uint32_t id) const {
  std::vector<float> y(coarse_.begin() + std::ptrdiff_t(list_of_[id] * dim_), coarse_.begin() + std::ptrdiff_t((list_of_[id] + 1) * dim_));
  for (size_t s = 0; s < m_; s++)
    for (size_t e = 0; e < sub_; e++) y[s * sub_ + e] += books_[(s * kc_ + codes_[id * m_ + s]) * sub_ + e];
  return y;
}

std::vector<IvfPq::Hit> IvfPq::search(const float* q, size_t k, size_t probes) const {
  auto order = exact_knn(coarse_, dim_, q, probes);
  std::vector<Hit> hits;
  std::vector<float> table(m_ * kc_), rq(dim_);
  for (auto& [cd, j] : order) {
    for (size_t e = 0; e < dim_; e++) rq[e] = q[e] - coarse_[j * dim_ + e];
    for (size_t s = 0; s < m_; s++)
      for (size_t c = 0; c < kc_; c++) table[s * kc_ + c] = l2(&rq[s * sub_], &books_[(s * kc_ + c) * sub_], sub_);
    for (uint32_t id : inv_[j]) {
      float d = 0;
      for (size_t s = 0; s < m_; s++) d += table[s * kc_ + codes_[id * m_ + s]];
      hits.push_back({d, err_[id], id});
    }
  }
  std::sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.approx != b.approx ? a.approx < b.approx : a.id < b.id; });
  if (hits.size() > k) hits.resize(k);
  return hits;
}

std::vector<Neighbor> IvfPq::refine(const float* q, size_t k, size_t probes, const std::vector<float>& x, size_t* checked) const {
  auto hits = search(q, SIZE_MAX, probes);
  // Lower bound on the true distance, by the triangle inequality through the reconstruction. The slack covers rounding.
  std::vector<std::pair<float, uint32_t>> lb;
  for (auto& h : hits) lb.push_back({std::max(0.f, std::sqrt(h.approx) - h.bound) * 0.9999f - 1e-4f, h.id});
  std::sort(lb.begin(), lb.end());
  std::priority_queue<Neighbor> top;
  for (auto& [b, id] : lb) {
    if (top.size() >= k && b > std::sqrt(top.top().first)) break;
    if (checked) ++*checked;
    Neighbor n{l2(q, &x[id * dim_], dim_), id};
    if (top.size() < k) top.push(n);
    else if (n < top.top()) { top.pop(); top.push(n); }
  }
  std::vector<Neighbor> o;
  for (; !top.empty(); top.pop()) o.push_back(top.top());
  std::reverse(o.begin(), o.end());
  return o;
}

}  // namespace cc
