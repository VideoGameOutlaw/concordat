#include "rank/neardup.hpp"

#include <algorithm>
#include <bit>
#include <map>

#include "core/rng.hpp"

namespace cc {

std::set<uint64_t> shingles(const std::vector<std::string>& w, size_t n) {
  std::set<uint64_t> o;
  for (size_t i = 0; n && i + n <= w.size(); i++) {
    uint64_t h = 0;
    for (size_t k = 0; k < n; k++) h = hash64(w[i + k].data(), w[i + k].size(), h);
    o.insert(h);
  }
  return o;
}

double jaccard(const std::set<uint64_t>& a, const std::set<uint64_t>& b) {
  size_t both = 0;
  for (uint64_t x : a) both += b.count(x);
  size_t all = a.size() + b.size() - both;
  return all ? double(both) / double(all) : 1;
}

std::vector<uint64_t> minhash(const std::set<uint64_t>& s, size_t k, uint64_t seed) {
  std::vector<uint64_t> o(k, UINT64_MAX);
  for (uint64_t x : s)
    for (size_t i = 0; i < k; i++) o[i] = std::min(o[i], mix64(x ^ mix64(seed + i * 0x9E3779B97F4A7C15ull)));
  return o;
}

double minhash_estimate(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
  size_t same = 0;
  for (size_t i = 0; i < a.size(); i++) same += a[i] == b[i];
  return a.empty() ? 0 : double(same) / double(a.size());
}

std::vector<std::pair<uint32_t, uint32_t>> lsh_pairs(const std::vector<std::vector<uint64_t>>& sig, size_t bands) {
  std::set<std::pair<uint32_t, uint32_t>> o;
  size_t rows = sig.empty() ? 0 : sig[0].size() / bands;
  for (size_t b = 0; b < bands; b++) {
    std::map<std::vector<uint64_t>, std::vector<uint32_t>> m;
    for (size_t i = 0; i < sig.size(); i++) m[{sig[i].begin() + std::ptrdiff_t(b * rows), sig[i].begin() + std::ptrdiff_t((b + 1) * rows)}].push_back(uint32_t(i));
    for (auto& [k, v] : m)
      for (size_t i = 0; i < v.size(); i++) for (size_t j = i + 1; j < v.size(); j++) o.insert({v[i], v[j]});
  }
  return {o.begin(), o.end()};
}

uint64_t simhash(const std::vector<std::string>& words) {
  int v[64] = {};
  for (auto& w : words) {
    uint64_t h = hash64(w.data(), w.size());
    for (int b = 0; b < 64; b++) v[b] += h >> b & 1 ? 1 : -1;
  }
  uint64_t o = 0;
  for (int b = 0; b < 64; b++) if (v[b] > 0) o |= 1ull << b;
  return o;
}

int hamming(uint64_t a, uint64_t b) { return std::popcount(a ^ b); }

std::vector<Fingerprint> winnow(std::string_view t, size_t k, size_t w) {
  std::vector<Fingerprint> o;
  if (t.size() < k || !w) return o;
  std::vector<uint64_t> h;
  for (size_t i = 0; i + k <= t.size(); i++) h.push_back(hash64(t.data() + i, k));
  size_t last = SIZE_MAX;
  for (size_t i = 0; i + std::min(w, h.size()) <= h.size(); i++) {
    size_t m = i;
    for (size_t j = i; j < i + std::min(w, h.size()); j++) if (h[j] <= h[m]) m = j;
    if (m != last) { o.push_back({h[m], uint32_t(m)}); last = m; }
  }
  return o;
}

}  // namespace cc
