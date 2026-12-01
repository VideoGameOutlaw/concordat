// SplitMix64. The standard distributions are not portable between libraries, so every draw is defined here.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace cc {

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed) {}
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint64_t below(uint64_t n) { return n ? next() % n : 0; }
  int range(int lo, int hi) { return lo + int(below(uint64_t(hi - lo + 1))); }
  double unit() { return double(next() >> 11) * 0x1p-53; }
  bool chance(double p) { return unit() < p; }
  double normal() {
    double u = 1 - unit(), v = unit();
    return std::sqrt(-2 * std::log(u)) * std::cos(6.283185307179586 * v);
  }
};

// Zipf draws by inverting a cumulative table.
struct Zipf {
  std::vector<double> cdf;
  Zipf(size_t n, double s) {
    double t = 0;
    for (size_t i = 0; i < n; i++) cdf.push_back(t += 1 / std::pow(double(i + 1), s));
    for (auto& c : cdf) c /= t;
  }
  size_t draw(Rng& r) const {
    double u = r.unit();
    size_t lo = 0, hi = cdf.size() - 1;
    while (lo < hi) {
      size_t m = (lo + hi) / 2;
      if (cdf[m] > u) hi = m; else lo = m + 1;
    }
    return lo;
  }
};

inline uint64_t mix64(uint64_t z) {
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

inline uint64_t hash64(const char* p, size_t n, uint64_t seed = 0) {
  uint64_t h = 0xcbf29ce484222325ull ^ mix64(seed + 0x9E3779B97F4A7C15ull);
  for (size_t i = 0; i < n; i++) h = (h ^ uint8_t(p[i])) * 0x100000001b3ull;
  return mix64(h);
}

}  // namespace cc
