#include "rank/eval.hpp"

#include <algorithm>
#include <cmath>

namespace cc {

namespace {
int grade(const Grades& g, const std::string& d) {
  auto it = g.find(d);
  return it == g.end() ? 0 : it->second;
}
size_t relevant(const Grades& g) {
  size_t n = 0;
  for (auto& [d, x] : g) n += x > 0;
  return n;
}
}  // namespace

double precision_at(const Run& r, const Grades& g, size_t k) {
  double n = 0;
  for (size_t i = 0; i < std::min(k, r.size()); i++) n += grade(g, r[i]) > 0;
  return k ? n / double(k) : 0;
}

double recall_at(const Run& r, const Grades& g, size_t k) {
  size_t rel = relevant(g);
  return rel ? precision_at(r, g, k) * double(k) / double(rel) : 0;
}

double reciprocal_rank(const Run& r, const Grades& g) {
  for (size_t i = 0; i < r.size(); i++) if (grade(g, r[i]) > 0) return 1 / double(i + 1);
  return 0;
}

double average_precision(const Run& r, const Grades& g) {
  size_t rel = relevant(g);
  double hits = 0, s = 0;
  for (size_t i = 0; i < r.size(); i++)
    if (grade(g, r[i]) > 0) s += ++hits / double(i + 1);
  return rel ? s / double(rel) : 0;
}

double dcg(const Run& r, const Grades& g, size_t k) {
  double s = 0;
  for (size_t i = 0; i < std::min(k, r.size()); i++) s += (std::exp2(grade(g, r[i])) - 1) / std::log2(double(i) + 2);
  return s;
}

double ndcg(const Run& r, const Grades& g, size_t k) {
  std::vector<std::pair<int, std::string>> v;
  for (auto& [d, x] : g) v.push_back({-x, d});
  std::sort(v.begin(), v.end());
  Run ideal;
  for (auto& [x, d] : v) ideal.push_back(d);
  double best = dcg(ideal, g, k);
  return best > 0 ? dcg(r, g, k) / best : 0;
}

double err(const Run& r, const Grades& g, size_t k, int mx) {
  double s = 0, go = 1;
  for (size_t i = 0; i < std::min(k, r.size()); i++) {
    double stop = (std::exp2(grade(g, r[i])) - 1) / std::exp2(mx);
    s += go * stop / double(i + 1);
    go *= 1 - stop;
  }
  return s;
}

double rbp(const Run& r, const Grades& g, double p) {
  double s = 0, w = 1 - p;
  for (auto& d : r) {
    if (grade(g, d) > 0) s += w;
    w *= p;
  }
  return s;
}

double alpha_ndcg(const Run& r, const std::map<std::string, std::vector<int>>& topics, double alpha, size_t k) {
  auto gain = [&](const std::string& d, const std::map<int, int>& seen) {
    double g = 0;
    if (auto it = topics.find(d); it != topics.end())
      for (int t : it->second) {
        auto s = seen.find(t);
        g += std::pow(1 - alpha, s == seen.end() ? 0 : s->second);
      }
    return g;
  };
  auto value = [&](const Run& run) {
    std::map<int, int> seen;
    double s = 0;
    for (size_t i = 0; i < std::min(k, run.size()); i++) {
      s += gain(run[i], seen) / std::log2(double(i) + 2);
      if (auto it = topics.find(run[i]); it != topics.end()) for (int t : it->second) seen[t]++;
    }
    return s;
  };
  Run ideal;  // greedy ideal, the usual approximation
  std::map<int, int> seen;
  std::map<std::string, std::vector<int>> left = topics;
  while (!left.empty() && ideal.size() < k) {
    auto best = left.begin();
    double bg = -1;
    for (auto it = left.begin(); it != left.end(); ++it)
      if (double g = gain(it->first, seen); g > bg) { bg = g; best = it; }
    ideal.push_back(best->first);
    for (int t : best->second) seen[t]++;
    left.erase(best);
  }
  double b = value(ideal);
  return b > 0 ? value(r) / b : 0;
}

double incomplete_beta(double a, double b, double x) {
  if (x <= 0) return 0;
  if (x >= 1) return 1;
  if (x > (a + 1) / (a + b + 2)) return 1 - incomplete_beta(b, a, 1 - x);
  double front = std::exp(std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b) + a * std::log(x) + b * std::log(1 - x)) / a;
  // Lentz's continued fraction.
  double f = 1, c = 1, d = 0;
  for (int i = 0; i <= 300; i++) {
    int m = i / 2;
    double num = i == 0 ? 1 : i % 2 == 0 ? m * (b - m) * x / ((a + 2 * m - 1) * (a + 2 * m)) : -(a + m) * (a + b + m) * x / ((a + 2 * m) * (a + 2 * m + 1));
    d = 1 + num * d;
    d = 1 / (std::fabs(d) < 1e-300 ? 1e-300 : d);
    c = 1 + num / c;
    if (std::fabs(c) < 1e-300) c = 1e-300;
    f *= c * d;
    if (std::fabs(1 - c * d) < 1e-14) break;
  }
  return front * (f - 1);
}

Test paired_t(const std::vector<double>& a, const std::vector<double>& b) {
  double n = double(a.size()), mean = 0, var = 0;
  for (size_t i = 0; i < a.size(); i++) mean += (a[i] - b[i]) / n;
  for (size_t i = 0; i < a.size(); i++) var += (a[i] - b[i] - mean) * (a[i] - b[i] - mean) / (n - 1);
  if (n < 2) return {0, 1};
  if (var == 0) return {mean == 0 ? 0 : INFINITY, mean == 0 ? 1.0 : 0.0};
  double t = mean / std::sqrt(var / n), v = n - 1;
  return {t, incomplete_beta(v / 2, 0.5, v / (v + t * t))};
}

Test wilcoxon(const std::vector<double>& a, const std::vector<double>& b) {
  std::vector<double> d;
  for (size_t i = 0; i < a.size(); i++) if (a[i] != b[i]) d.push_back(a[i] - b[i]);
  std::sort(d.begin(), d.end(), [](double x, double y) { return std::fabs(x) < std::fabs(y); });
  size_t n = d.size();
  if (!n) return {0, 1};
  double wp = 0, tie = 0;
  bool ties = false;
  for (size_t i = 0; i < n;) {
    size_t j = i;
    while (j < n && std::fabs(d[j]) == std::fabs(d[i])) j++;
    double rank = (double(i + 1) + double(j)) / 2, t = double(j - i);
    ties |= j - i > 1;
    tie += t * t * t - t;
    for (; i < j; i++) if (d[i] > 0) wp += rank;
  }
  double total = double(n * (n + 1)) / 2, w = std::min(wp, total - wp);
  if (n <= 25 && !ties) {
    std::vector<double> ways(size_t(total) + 1, 0);
    ways[0] = 1;
    for (size_t r = 1; r <= n; r++) for (size_t s = ways.size(); s-- > r;) ways[s] += ways[s - r];
    double c = 0;
    for (size_t s = 0; double(s) <= w; s++) c += ways[s];
    return {w, std::min(1.0, 2 * c / std::exp2(double(n)))};
  }
  double nn = double(n), sd = std::sqrt(nn * (nn + 1) * (2 * nn + 1) / 24 - tie / 48), z = (w - total / 2) / sd;
  return {w, std::min(1.0, std::erfc(-z / std::sqrt(2.0)))};
}

Test randomization(const std::vector<double>& a, const std::vector<double>& b, int rounds, uint64_t seed) {
  size_t n = a.size();
  std::vector<double> d;
  double obs = 0;
  for (size_t i = 0; i < n; i++) { d.push_back(a[i] - b[i]); obs += d[i]; }
  auto extreme = [&](double s) { return std::fabs(s) >= std::fabs(obs) - 1e-12; };
  double hit = 0, all = 0;
  if (n <= 16) {
    for (uint32_t m = 0; m < 1u << n; m++) {
      double s = 0;
      for (size_t i = 0; i < n; i++) s += m >> i & 1 ? -d[i] : d[i];
      hit += extreme(s);
      all++;
    }
  } else {
    Rng r(seed);
    hit = all = 1;
    for (int k = 0; k < rounds; k++) {
      double s = 0;
      for (double x : d) s += r.next() & 1 ? -x : x;
      hit += extreme(s);
      all++;
    }
  }
  return {obs / double(n), hit / all};
}

std::vector<bool> click_pbm(const Run& shown, const Grades& g, const std::vector<double>& ex, int mx, Rng& r) {
  std::vector<bool> o;
  for (size_t i = 0; i < shown.size(); i++) {
    double attract = 0.05 + 0.9 * (std::exp2(grade(g, shown[i])) - 1) / (std::exp2(mx) - 1);
    o.push_back(r.chance((i < ex.size() ? ex[i] : 0) * attract));
  }
  return o;
}

std::vector<bool> click_cascade(const Run& shown, const Grades& g, int mx, double leave, Rng& r) {
  std::vector<bool> o(shown.size(), false);
  for (size_t i = 0; i < shown.size(); i++) {
    double p = 0.05 + 0.9 * (std::exp2(grade(g, shown[i])) - 1) / (std::exp2(mx) - 1);
    o[i] = r.chance(p);
    if (o[i] && r.chance(p)) break;
    if (r.chance(leave)) break;
  }
  return o;
}

double pbm_log_likelihood(const std::vector<Session>& ss, const PositionModel& m) {
  double ll = 0;
  for (auto& s : ss)
    for (size_t i = 0; i < s.shown.size() && i < m.examine.size(); i++) {
      double p = std::clamp(m.examine[i] * m.attract.at(s.query + "/" + s.shown[i]), 1e-12, 1 - 1e-12);
      ll += std::log(s.click[i] ? p : 1 - p);
    }
  return ll;
}

PositionModel fit_pbm(const std::vector<Session>& ss, size_t ranks, int rounds) {
  PositionModel m;
  m.examine.assign(ranks, 0.5);
  for (auto& s : ss) for (auto& d : s.shown) m.attract[s.query + "/" + d] = 0.5;
  for (int it = 0; it < rounds; it++) {
    std::vector<double> en(ranks, 0), ed(ranks, 0);
    std::map<std::string, std::pair<double, double>> a;
    for (auto& s : ss)
      for (size_t i = 0; i < s.shown.size() && i < ranks; i++) {
        std::string key = s.query + "/" + s.shown[i];
        double e = m.examine[i], t = m.attract[key], none = std::max(1e-12, 1 - e * t);
        auto& x = a[key];
        en[i] += s.click[i] ? 1 : e * (1 - t) / none;
        ed[i] += 1;
        x.first += s.click[i] ? 1 : t * (1 - e) / none;
        x.second += 1;
      }
    for (size_t i = 0; i < ranks; i++) if (ed[i] > 0) m.examine[i] = en[i] / ed[i];
    for (auto& [k, x] : a) m.attract[k] = x.first / x.second;
  }
  return m;
}

Interleaved team_draft(const Run& a, const Run& b, size_t k, Rng& r) {
  Interleaved o;
  size_t na = 0, nb = 0;
  auto used = [&](const std::string& d) { return std::find(o.shown.begin(), o.shown.end(), d) != o.shown.end(); };
  while (o.shown.size() < k) {
    bool turn_a = na < nb || (na == nb && r.next() & 1);
    bool placed = false;
    for (int tries = 0; tries < 2 && !placed; tries++, turn_a = !turn_a)
      for (auto& d : turn_a ? a : b)
        if (!used(d)) {
          o.shown.push_back(d);
          o.team.push_back(turn_a ? 0 : 1);
          (turn_a ? na : nb)++;
          placed = true;
          break;
        }
    if (!placed) break;
  }
  return o;
}

int interleave_winner(const Interleaved& i, const std::vector<bool>& c) {
  int d = 0;
  for (size_t k = 0; k < c.size(); k++) if (c[k]) d += i.team[k] == 0 ? 1 : -1;
  return d > 0 ? 1 : d < 0 ? -1 : 0;
}

}  // namespace cc
