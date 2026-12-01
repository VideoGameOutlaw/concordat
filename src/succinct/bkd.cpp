#include "succinct/bkd.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/codecs.hpp"

namespace cc {

// Node: per dimension varint(min), varint(max - min). Inner nodes (count > kLeaf) then store varint(left byte length),
// the left subtree holding count/2 points and the right subtree. Leaves store packed values then packed documents.

namespace {

void node(ByteWriter& w, BkdPoint* p, size_t n, int dims) {
  std::array<uint64_t, 2> lo{}, hi{};
  for (int d = 0; d < dims; d++) {
    lo[size_t(d)] = UINT64_MAX;
    for (size_t i = 0; i < n; i++) {
      lo[size_t(d)] = std::min(lo[size_t(d)], p[i].v[size_t(d)]);
      hi[size_t(d)] = std::max(hi[size_t(d)], p[i].v[size_t(d)]);
    }
    w.varint(lo[size_t(d)]);
    w.varint(hi[size_t(d)] - lo[size_t(d)]);
  }
  if (n <= Bkd::kLeaf) {
    std::sort(p, p + n, [](auto& a, auto& b) { return a.doc < b.doc; });
    for (int d = 0; d < dims; d++) {
      std::vector<uint64_t> v;
      for (size_t i = 0; i < n; i++) v.push_back(p[i].v[size_t(d)] - lo[size_t(d)]);
      pack_bits(w, v, bit_width64(hi[size_t(d)] - lo[size_t(d)]));
    }
    U32s docs;
    for (size_t i = 0; i < n; i++) docs.push_back(i ? p[i].doc - p[i - 1].doc : p[i].doc);
    encode_block(w, docs);
    return;
  }
  size_t d = dims == 2 && hi[1] - lo[1] > hi[0] - lo[0] ? 1 : 0, m = n / 2;
  std::nth_element(p, p + m, p + n, [&](auto& a, auto& b) {
    if (a.v[d] != b.v[d]) return a.v[d] < b.v[d];
    if (a.doc != b.doc) return a.doc < b.doc;
    return a.v[1 - d] < b.v[1 - d];
  });
  ByteWriter left;
  node(left, p, m, dims);
  w.blob(left.out);
  node(w, p + m, n - m, dims);
}

}  // namespace

void Bkd::build(ByteWriter& w, std::vector<BkdPoint> pts, int dims) {
  w.varint(pts.size());
  w.u8(uint8_t(dims));
  if (!pts.empty()) node(w, pts.data(), pts.size(), dims);
}

Bkd::Bkd(Span s) : s_(s) {
  ByteReader r(s);
  n_ = r.varint32();
  dims_ = r.u8();
  if (dims_ < 1 || dims_ > 2) throw FormatError("bkd dimensions");
  base_ = r.pos();
}

void Bkd::leaf(ByteReader& r, size_t count, const Box& b, std::vector<BkdPoint>& out) const {
  out.assign(count, {});
  for (int d = 0; d < dims_; d++) {
    auto& e = b[size_t(d)];
    int bits = bit_width64(e[1] - e[0]);
    PackedReader pr(r.take(PackedReader::bytes(count, bits)), bits, count);
    for (size_t i = 0; i < count; i++) out[i].v[size_t(d)] = e[0] + pr.get(i);
  }
  U32s docs;
  decode_block(r, count, docs);
  uint32_t doc = 0;
  for (size_t i = 0; i < count; i++) out[i].doc = doc += docs[i];
}

size_t Bkd::walk(size_t at, size_t count, const Relate& rel, const Accept& ok, const Emit& emit, bool inside, int depth) const {
  if (depth > 64) throw FormatError("bkd depth");
  ByteReader r(s_, at);
  Box b{};
  for (int d = 0; d < dims_; d++) {
    b[size_t(d)][0] = r.varint();
    b[size_t(d)][1] = b[size_t(d)][0] + r.varint();
  }
  if (!inside) {
    Relation x = rel(b);
    if (x == Outside) return 0;
    inside = x == Inside;
  }
  if (count <= kLeaf) {
    std::vector<BkdPoint> pts;
    leaf(r, count, b, pts);
    for (auto& p : pts)
      if (inside || ok(p)) emit(p.doc);
    return inside ? 0 : count;
  }
  size_t len = size_t(r.varint()), l = r.pos(), m = count / 2;
  if (len > r.left()) throw FormatError("bkd subtree");
  return walk(l, m, rel, ok, emit, inside, depth + 1) + walk(l + len, count - m, rel, ok, emit, inside, depth + 1);
}

size_t Bkd::query(const Relate& rel, const Accept& ok, const Emit& emit) const {
  return n_ ? walk(base_, n_, rel, ok, emit, false, 0) : 0;
}

size_t Bkd::range(const Box& q, const Emit& emit) const {
  return query(
      [&](const Box& b) {
        bool in = true;
        for (size_t d = 0; d < size_t(dims_); d++) {
          if (b[d][1] < q[d][0] || b[d][0] > q[d][1]) return Outside;
          in &= b[d][0] >= q[d][0] && b[d][1] <= q[d][1];
        }
        return in ? Inside : Crosses;
      },
      [&](const BkdPoint& p) {
        for (size_t d = 0; d < size_t(dims_); d++)
          if (p.v[d] < q[d][0] || p.v[d] > q[d][1]) return false;
        return true;
      },
      emit);
}

void Bkd::all(const std::function<void(const BkdPoint&)>& f) const {
  query([](const Box&) { return Crosses; }, [&](const BkdPoint& p) { f(p); return false; }, [](uint32_t) {});
}

uint64_t sortable(double d) {
  if (d == 0) d = 0;  // one zero
  uint64_t u = std::bit_cast<uint64_t>(d);
  return u >> 63 ? ~u : u | 1ull << 63;
}

double unsortable(uint64_t u) { return std::bit_cast<double>(u >> 63 ? u & ~(1ull << 63) : ~u); }

uint32_t geo_encode(double deg, double range) {
  double x = std::floor((deg + range) / (2 * range) * 4294967296.0);
  return uint32_t(std::clamp(x, 0.0, 4294967295.0));
}

double geo_decode(uint32_t v, double range) { return (double(v) + 0.5) / 4294967296.0 * 2 * range - range; }

double haversine_km(double a1, double o1, double a2, double o2) {
  constexpr double k = 3.14159265358979323846 / 180;
  double s = std::sin((a2 - a1) * k / 2), t = std::sin((o2 - o1) * k / 2);
  double h = s * s + std::cos(a1 * k) * std::cos(a2 * k) * t * t;
  return 2 * 6371.0088 * std::asin(std::sqrt(std::min(1.0, h)));
}

}  // namespace cc
