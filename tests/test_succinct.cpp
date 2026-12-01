#include <algorithm>
#include <map>
#include <set>

#include "check.hpp"
#include "core/rng.hpp"
#include "succinct/bkd.hpp"
#include "succinct/fm.hpp"
#include "vector/ann.hpp"

using namespace cc;

namespace {
std::string text(Rng& r, int alpha, size_t max) {
  std::string s;
  for (size_t n = r.below(max + 1); n; n--) s += char((r.chance(0.02) ? 200 : 'a') + r.below(uint64_t(alpha)));
  return s;
}
}  // namespace

TEST(suffix_and_lcp_arrays) {
  Rng r(1);
  for (int t = 0; t < 600; t++) {
    auto s = text(r, 1 + t % 4, 60);
    if (t % 10 == 0) for (int k = 0; k < 4; k++) s += s;
    if (s.size() > 400) s.resize(400);
    auto sa = suffix_array(s);
    std::vector<int32_t> want;
    for (size_t i = 0; i < s.size(); i++) want.push_back(int32_t(i));
    std::sort(want.begin(), want.end(), [&](int32_t a, int32_t b) { return s.compare(size_t(a), std::string::npos, s, size_t(b), std::string::npos) < 0; });
    CHECK(sa == want);
    auto lcp = lcp_array(s, sa);
    for (size_t i = 1; i < sa.size(); i++) {
      size_t h = 0, a = size_t(sa[i]), b = size_t(sa[i - 1]);
      while (a + h < s.size() && b + h < s.size() && s[a + h] == s[b + h]) h++;
      CHECK(size_t(lcp[i]) == h);
    }
  }
}

TEST(wavelet_matrix_operations) {
  Rng r(2);
  for (int t = 0; t < 120; t++) {
    auto s = text(r, 1 + t % 6, 300);
    WaveletMatrix w;
    w.build(s);
    for (int k = 0; k < 40; k++) {
      size_t i = r.below(s.size() + 1);
      uint8_t c = uint8_t('a' + r.below(7));
      CHECK(w.rank(c, i) == size_t(std::count(s.begin(), s.begin() + std::ptrdiff_t(i), char(c))));
      if (i < s.size()) {
        CHECK(w.access(i) == uint8_t(s[i]));
        size_t hi = i + 1 + r.below(s.size() - i), kth = r.below(hi - i);
        std::vector<uint8_t> v;
        for (size_t x = i; x < hi; x++) v.push_back(uint8_t(s[x]));
        std::sort(v.begin(), v.end());
        CHECK(w.quantile(i, hi, kth) == v[kth]);
      }
    }
  }
}

TEST(fm_index_against_naive) {
  Rng r(3);
  for (int t = 0; t < 200; t++) {
    std::vector<std::string> docs;
    for (size_t n = r.below(12); n; n--) docs.push_back(text(r, 1 + t % 4, 60));
    ByteWriter w;
    FmIndex::build(w, docs, 1 + r.below(20));
    FmIndex f{Span(w.out)};
    for (uint32_t d = 0; d < docs.size(); d++) CHECK(f.extract(d) == docs[d]);
    for (int k = 0; k < 25; k++) {
      std::string p = text(r, 1 + t % 4, 5);
      if (!docs.empty() && r.chance(0.5)) { auto& d = docs[r.below(docs.size())]; if (!d.empty()) p = d.substr(r.below(d.size()), 1 + r.below(6)); }
      std::vector<FmIndex::Hit> want;
      if (!p.empty())
        for (uint32_t d = 0; d < docs.size(); d++)
          for (size_t at = docs[d].find(p); at != std::string::npos; at = docs[d].find(p, at + 1)) want.push_back({d, uint32_t(at)});
      CHECK(f.locate(p) == want);
      CHECK(f.count(p) == want.size());
    }
  }
}

TEST(bkd_against_scan) {
  Rng r(4);
  for (int t = 0; t < 300; t++) {
    int dims = 1 + t % 2;
    std::vector<BkdPoint> pts;
    uint64_t span = t % 3 ? 50 : UINT64_MAX;
    uint32_t doc = 0;
    for (size_t n = r.below(t % 10 == 0 ? 3000 : 300); n; n--) {
      BkdPoint p;
      p.v[0] = r.below(span);
      if (dims == 2) p.v[1] = r.below(span);
      p.doc = doc += r.chance(0.8);
      pts.push_back(p);
    }
    ByteWriter w;
    Bkd::build(w, pts, dims);
    Bkd b{Span(w.out)};
    CHECK(b.size() == pts.size());
    for (int k = 0; k < 15; k++) {
      Bkd::Box q{};
      for (size_t d = 0; d < 2; d++) { q[d][0] = r.below(span); q[d][1] = r.below(span); if (q[d][0] > q[d][1]) std::swap(q[d][0], q[d][1]); }
      std::multiset<uint32_t> got, want;
      b.range(q, [&](uint32_t d) { got.insert(d); });
      for (auto& p : pts) if (p.v[0] >= q[0][0] && p.v[0] <= q[0][1] && (dims == 1 || (p.v[1] >= q[1][0] && p.v[1] <= q[1][1]))) want.insert(p.doc);
      CHECK(got == want);
    }
  }
  for (int i = 0; i < 5000; i++) {
    double a = std::ldexp(r.unit() - 0.5, int(r.below(80)) - 40), c = r.chance(0.1) ? 0 : std::ldexp(r.unit() - 0.5, int(r.below(80)) - 40);
    CHECK((a < c) == (sortable(a) < sortable(c)));
    CHECK(unsortable(sortable(a)) == a);
    double lat = r.unit() * 180 - 90;
    CHECK_NEAR(geo_decode(geo_encode(lat, 90), 90), lat, 180 / 4294967296.0);
  }
  CHECK(sortable(-0.0) == sortable(0.0));
  CHECK_NEAR(haversine_km(0, 0, 0, 90), 6371.0088 * 3.14159265358979 / 2, 1e-6);
  CHECK_NEAR(haversine_km(51.5, -0.1, 48.85, 2.35), 342.0, 4.0);
}

TEST(hnsw_recall) {
  Rng r(5);
  const size_t dim = 16, n = size_t(scaled(4000));
  std::vector<float> x, centres;
  for (size_t i = 0; i < 20 * dim; i++) centres.push_back(float(r.normal() * 2));
  for (size_t i = 0; i < n; i++) {
    size_t c = r.below(20);
    for (size_t d = 0; d < dim; d++) x.push_back(centres[c * dim + d] + float(r.normal()));
  }
  Hnsw h(dim);
  for (size_t i = 0; i < n; i++) h.add(&x[i * dim]);
  ByteWriter w;
  h.encode(w);
  ByteReader rd(w.out);
  Hnsw g = Hnsw::decode(rd);
  double hit = 0, cost = 0;
  const int queries = 100;
  for (int q = 0; q < queries; q++) {
    std::vector<float> v;
    size_t c = r.below(20);
    for (size_t d = 0; d < dim; d++) v.push_back(centres[c * dim + d] + float(r.normal()));
    auto want = exact_knn(x, dim, v.data(), 10);
    size_t seen = 0;
    auto got = h.search(v.data(), 10, 100, {}, &seen);
    CHECK(got == g.search(v.data(), 10, 100));
    CHECK(std::is_sorted(got.begin(), got.end()));
    for (auto& a : got) { for (auto& b : want) hit += a == b; CHECK(a.first == l2(v.data(), &x[a.second * dim], dim)); }
    cost += double(seen);
    auto odd = h.search(v.data(), 10, 200, [](uint32_t i) { return i % 2 == 1; });
    for (auto& a : odd) CHECK(a.second % 2 == 1);
  }
  double recall = hit / (10 * queries);
  CHECK_MSG(recall >= 0.97, "recall " + std::to_string(recall));
  std::printf("       hnsw: n=%zu recall@10=%.4f mean distances=%.0f\n", n, recall, cost / queries);
}

TEST(ivf_pq_bounds_and_refinement) {
  Rng r(6);
  const size_t dim = 16, n = 2000;
  std::vector<float> x;
  for (size_t i = 0; i < n * dim; i++) x.push_back(float(r.normal() + double(i / dim % 8)));
  IvfPq p;
  p.train(x, dim, 24, 8);
  double checked = 0;
  for (int q = 0; q < 60; q++) {
    std::vector<float> v;
    for (size_t d = 0; d < dim; d++) v.push_back(float(r.normal() + double(q % 8)));
    for (auto& h : p.search(v.data(), 300, 24)) {
      double truth = std::sqrt(double(l2(v.data(), &x[h.id * dim], dim)));
      CHECK(std::fabs(std::sqrt(double(h.approx)) - truth) <= double(h.bound) * 1.0001 + 1e-3);
    }
    size_t c = 0;
    // With every list probed, bound-driven refinement is exact.
    CHECK(p.refine(v.data(), 10, 24, x, &c) == exact_knn(x, dim, v.data(), 10));
    checked += double(c);
  }
  std::printf("       ivf-pq: 8-byte codes, refinement reads %.1f%% of vectors for an exact answer\n", checked / 60 / double(n) * 100);
}
