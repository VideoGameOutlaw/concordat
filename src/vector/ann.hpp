// Approximate nearest neighbours under squared Euclidean distance: HNSW and IVF-PQ. Both are deterministic.
#pragma once
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "core/bytes.hpp"

namespace cc {

using Neighbor = std::pair<float, uint32_t>;  // (distance, id), ascending with ties by id

float l2(const float* a, const float* b, size_t d);
std::vector<Neighbor> exact_knn(const std::vector<float>& data, size_t dim, const float* q, size_t k);

class Hnsw {
 public:
  Hnsw(size_t dim = 0, size_t m = 12, size_t ef_build = 80, uint64_t seed = 7) : dim_(dim), m_(m), efb_(ef_build), seed_(seed) {}
  void add(const float* v);
  size_t size() const { return level_.size(); }
  size_t dim() const { return dim_; }
  const float* vec(size_t i) const { return data_.data() + i * dim_; }
  // `allow` filters results but not the walk. `visited` receives the number of distances computed.
  std::vector<Neighbor> search(const float* q, size_t k, size_t ef, const std::function<bool(uint32_t)>& allow = {}, size_t* visited = nullptr) const;
  void encode(ByteWriter& w) const;
  static Hnsw decode(ByteReader& r);

 private:
  std::vector<Neighbor> layer(const float* q, std::vector<Neighbor> entry, size_t ef, size_t lv, size_t* visited) const;
  std::vector<uint32_t> choose(std::vector<Neighbor> cand, size_t m) const;
  size_t dim_, m_, efb_;
  uint64_t seed_;
  std::vector<float> data_;
  std::vector<uint8_t> level_;
  std::vector<std::vector<std::vector<uint32_t>>> links_;  // [node][level]
  uint32_t entry_ = 0;
};

std::vector<float> kmeans(const std::vector<float>& x, size_t dim, size_t k, int iters, uint64_t seed);

class IvfPq {
 public:
  // m sub-quantisers of 8 bits (fewer centroids when there is little data).
  void train(const std::vector<float>& x, size_t dim, size_t lists, size_t m, uint64_t seed = 11);
  struct Hit { float approx; float bound; uint32_t id; };  // |sqrt(approx) - true distance| <= bound
  std::vector<Hit> search(const float* q, size_t k, size_t probes) const;
  // Exact answer for the probed lists: candidates are re-ranked until the bound rules the rest out.
  std::vector<Neighbor> refine(const float* q, size_t k, size_t probes, const std::vector<float>& x, size_t* checked = nullptr) const;
  size_t code_bytes() const { return m_; }
  std::vector<float> reconstruct(uint32_t id) const;

 private:
  size_t dim_ = 0, lists_ = 0, m_ = 0, sub_ = 0, kc_ = 0;
  std::vector<float> coarse_, books_, err_;
  std::vector<uint8_t> codes_;
  std::vector<uint32_t> list_of_;
  std::vector<std::vector<uint32_t>> inv_;
};

}  // namespace cc
