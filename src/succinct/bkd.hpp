// Block k-d tree over one- or two-dimensional unsigned points. Built by recursive median splits on the widest
// dimension; every node stores its tight bounding box, leaves hold up to 64 points bit-packed against their minimum.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "core/bytes.hpp"

namespace cc {

struct BkdPoint {
  std::array<uint64_t, 2> v{};
  uint32_t doc = 0;
};

class Bkd {
 public:
  static constexpr size_t kLeaf = 64;
  static void build(ByteWriter& w, std::vector<BkdPoint> pts, int dims);
  Bkd() = default;
  explicit Bkd(Span s);
  size_t size() const { return n_; }
  enum Relation { Outside, Crosses, Inside };
  using Box = std::array<std::array<uint64_t, 2>, 2>;  // [dim][lo, hi], inclusive
  using Relate = std::function<Relation(const Box&)>;
  using Accept = std::function<bool(const BkdPoint&)>;
  using Emit = std::function<void(uint32_t)>;
  // Emits documents of matching points; returns how many points were tested one by one.
  size_t query(const Relate& rel, const Accept& ok, const Emit& emit) const;
  size_t range(const Box& q, const Emit& emit) const;
  void all(const std::function<void(const BkdPoint&)>& f) const;

 private:
  size_t walk(size_t at, size_t count, const Relate& rel, const Accept& ok, const Emit& emit, bool inside, int depth) const;
  void leaf(ByteReader& r, size_t count, const Box& b, std::vector<BkdPoint>& out) const;
  Span s_;
  size_t n_ = 0, base_ = 0;
  int dims_ = 1;
};

// Order-preserving map from doubles (no NaN) to unsigned integers, and back.
uint64_t sortable(double d);
double unsortable(uint64_t u);
uint32_t geo_encode(double deg, double range);  // deg in [-range, range]
double geo_decode(uint32_t v, double range);
double haversine_km(double lat1, double lon1, double lat2, double lon2);

}  // namespace cc
