#include "rank/topics.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "core/rng.hpp"

namespace cc {

double frobenius(const Matrix& a) {
  double s = 0;
  for (auto& r : a) for (double x : r) s += x * x;
  return std::sqrt(s);
}

Svd svd(Matrix a) {
  size_t m = a.size(), n = m ? a[0].size() : 0;
  if (n > m) {
    Matrix t(n, std::vector<double>(m));
    for (size_t i = 0; i < m; i++) for (size_t j = 0; j < n; j++) t[j][i] = a[i][j];
    Svd r = svd(t);
    std::swap(r.u, r.v);
    return r;
  }
  Matrix v(n, std::vector<double>(n, 0));
  for (size_t i = 0; i < n; i++) v[i][i] = 1;
  for (int sweep = 0; sweep < 60; sweep++) {
    double off = 0;
    for (size_t p = 0; p + 1 < n; p++)
      for (size_t q = p + 1; q < n; q++) {
        double x = 0, y = 0, z = 0;
        for (size_t i = 0; i < m; i++) { x += a[i][p] * a[i][p]; y += a[i][q] * a[i][q]; z += a[i][p] * a[i][q]; }
        if (std::fabs(z) <= 1e-15 * std::sqrt(x * y) || z == 0) continue;
        off = std::max(off, std::fabs(z) / std::sqrt(x * y));
        double t = (y - x) / (2 * z), w = (t >= 0 ? 1 : -1) / (std::fabs(t) + std::sqrt(1 + t * t)), c = 1 / std::sqrt(1 + w * w), s = c * w;
        for (size_t i = 0; i < m; i++) { double e = a[i][p], f = a[i][q]; a[i][p] = c * e - s * f; a[i][q] = s * e + c * f; }
        for (size_t i = 0; i < n; i++) { double e = v[i][p], f = v[i][q]; v[i][p] = c * e - s * f; v[i][q] = s * e + c * f; }
      }
    if (off < 1e-14) break;
  }
  std::vector<double> s(n);
  for (size_t j = 0; j < n; j++) {
    double x = 0;
    for (size_t i = 0; i < m; i++) x += a[i][j] * a[i][j];
    s[j] = std::sqrt(x);
  }
  std::vector<size_t> o(n);
  std::iota(o.begin(), o.end(), 0);
  std::stable_sort(o.begin(), o.end(), [&](size_t x, size_t y) { return s[x] > s[y]; });
  Svd r;
  r.u.assign(m, std::vector<double>(n, 0));
  r.v.assign(n, std::vector<double>(n, 0));
  for (size_t k = 0; k < n; k++) {
    size_t j = o[k];
    r.s.push_back(s[j]);
    for (size_t i = 0; i < m; i++) r.u[i][k] = s[j] > 0 ? a[i][j] / s[j] : 0;
    for (size_t i = 0; i < n; i++) r.v[i][k] = v[i][j];
  }
  return r;
}

namespace {
Matrix mul(const Matrix& a, const Matrix& b, bool ta) {
  size_t m = ta ? a[0].size() : a.size(), k = b[0].size();
  Matrix o(m, std::vector<double>(k, 0));
  for (size_t i = 0; i < a.size(); i++)
    for (size_t j = 0; j < a[0].size(); j++) {
      double x = a[i][j];
      if (x == 0) continue;
      auto& out = o[ta ? j : i];
      auto& in = b[ta ? i : j];
      for (size_t c = 0; c < k; c++) out[c] += x * in[c];
    }
  return o;
}
void orthonormalise(Matrix& q) {
  for (size_t j = 0; j < q[0].size(); j++) {
    for (int twice = 0; twice < 2; twice++)
      for (size_t p = 0; p < j; p++) {
        double d = 0;
        for (auto& r : q) d += r[j] * r[p];
        for (auto& r : q) r[j] -= d * r[p];
      }
    double n = 0;
    for (auto& r : q) n += r[j] * r[j];
    n = std::sqrt(n);
    for (auto& r : q) r[j] = n > 1e-12 ? r[j] / n : 0;
  }
}
}  // namespace

Svd truncated_svd(const Matrix& a, size_t k, int power, uint64_t seed) {
  size_t m = a.size(), n = a[0].size(), l = std::min({k + 8, m, n});
  Rng r(seed);
  Matrix w(n, std::vector<double>(l));
  for (auto& row : w) for (auto& x : row) x = r.normal();
  Matrix q = mul(a, w, false);
  orthonormalise(q);
  for (int i = 0; i < power; i++) {
    Matrix z = mul(a, q, true);
    orthonormalise(z);
    q = mul(a, z, false);
    orthonormalise(q);
  }
  Svd b = svd(mul(a, q, true));  // a^T q = v s (u')^T, so a ~ (q u') s v^T
  k = std::min(k, b.s.size());
  Svd o;
  o.s.assign(b.s.begin(), b.s.begin() + std::ptrdiff_t(k));
  o.v = b.u;
  for (auto& row : o.v) row.resize(k);
  Matrix up = b.v;
  for (auto& row : up) row.resize(k);
  o.u = mul(q, up, false);
  return o;
}

Plsi plsi(const Matrix& c, size_t k, int rounds, uint64_t seed) {
  size_t m = c.size(), n = c[0].size();
  Rng r(seed);
  auto norm = [](std::vector<double>& v) {
    double s = std::accumulate(v.begin(), v.end(), 0.0);
    for (double& x : v) x = s > 0 ? x / s : 1 / double(v.size());
  };
  Plsi p;
  p.doc_topic.assign(m, std::vector<double>(k));
  p.topic_word.assign(k, std::vector<double>(n));
  for (auto* a : {&p.doc_topic, &p.topic_word}) for (auto& v : *a) { for (auto& x : v) x = 0.5 + r.unit(); norm(v); }
  std::vector<double> post(k);
  for (int it = 0; it < rounds; it++) {
    Matrix dt(m, std::vector<double>(k, 0)), tw(k, std::vector<double>(n, 0));
    double ll = 0;
    for (size_t d = 0; d < m; d++)
      for (size_t w = 0; w < n; w++) {
        if (c[d][w] == 0) continue;
        double z = 0;
        for (size_t t = 0; t < k; t++) z += post[t] = p.doc_topic[d][t] * p.topic_word[t][w];
        ll += c[d][w] * std::log(z);
        for (size_t t = 0; t < k; t++) {
          double x = c[d][w] * post[t] / z;
          dt[d][t] += x;
          tw[t][w] += x;
        }
      }
    p.history.push_back(ll);
    for (auto& v : dt) norm(v);
    for (auto& v : tw) norm(v);
    p.doc_topic = dt;
    p.topic_word = tw;
  }
  return p;
}

Lda::Lda(const Docs& d, size_t k, size_t v, double a, double b, uint64_t seed) : topics(k), words(v), alpha(a), beta(b) {
  Rng r(seed);
  doc_topic.assign(d.size(), std::vector<double>(k, 0));
  topic_word.assign(k, std::vector<double>(v, 0));
  topic_total.assign(k, 0);
  for (size_t i = 0; i < d.size(); i++) {
    z.emplace_back();
    for (uint32_t w : d[i]) {
      uint32_t t = uint32_t(r.below(k));
      z[i].push_back(t);
      doc_topic[i][t]++;
      topic_word[t][w]++;
      topic_total[t]++;
    }
  }
}

void Lda::sweep(const Docs& d, LdaRng& g) {
  Rng r(g.state);
  std::vector<double> p(topics);
  for (size_t i = 0; i < d.size(); i++)
    for (size_t j = 0; j < d[i].size(); j++) {
      uint32_t w = d[i][j], old = z[i][j];
      doc_topic[i][old]--;
      topic_word[old][w]--;
      topic_total[old]--;
      double s = 0;
      for (size_t t = 0; t < topics; t++) s += p[t] = (doc_topic[i][t] + alpha) * (topic_word[t][w] + beta) / (topic_total[t] + beta * double(words));
      double u = r.unit() * s;
      uint32_t t = 0;
      while (t + 1 < topics && (u -= p[t]) >= 0) t++;
      z[i][j] = t;
      doc_topic[i][t]++;
      topic_word[t][w]++;
      topic_total[t]++;
    }
  g.state = r.s;
}

double Lda::phi(size_t t, size_t w) const { return (topic_word[t][w] + beta) / (topic_total[t] + beta * double(words)); }
double Lda::theta(size_t d, size_t t) const { return (doc_topic[d][t] + alpha) / (double(z[d].size()) + alpha * double(topics)); }

double lda_log_joint(const Docs& d, const std::vector<std::vector<uint32_t>>& z, size_t k, size_t v, double a, double b) {
  Matrix tw(k, std::vector<double>(v, 0));
  std::vector<double> tot(k, 0);
  double s = 0;
  for (size_t i = 0; i < d.size(); i++) {
    std::vector<double> dt(k, 0);
    for (size_t j = 0; j < d[i].size(); j++) { dt[z[i][j]]++; tw[z[i][j]][d[i][j]]++; tot[z[i][j]]++; }
    s += std::lgamma(a * double(k)) - std::lgamma(a * double(k) + double(d[i].size()));
    for (double n : dt) s += std::lgamma(n + a) - std::lgamma(a);
  }
  for (size_t t = 0; t < k; t++) {
    s += std::lgamma(b * double(v)) - std::lgamma(b * double(v) + tot[t]);
    for (double n : tw[t]) s += std::lgamma(n + b) - std::lgamma(b);
  }
  return s;
}

}  // namespace cc
