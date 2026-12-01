// Suffix array (SA-IS), wavelet matrix and FM-index over bytes.
#pragma once
#include <compare>
#include <string>
#include <string_view>
#include <vector>

#include "core/bytes.hpp"
#include "core/codecs.hpp"

namespace cc {

// Suffix array of s by induced sorting; linear time.
std::vector<int32_t> suffix_array(std::string_view s);
// Kasai: lcp[i] = longest common prefix of suffixes sa[i-1] and sa[i].
std::vector<int32_t> lcp_array(std::string_view s, const std::vector<int32_t>& sa);

class RankBits {
 public:
  void assign(size_t n) { n_ = n; w_.assign(n / 64 + 1, 0); }
  void set(size_t i) { w_[i / 64] |= 1ull << (i % 64); }
  bool get(size_t i) const { return w_[i / 64] >> (i % 64) & 1; }
  void index();
  size_t rank1(size_t i) const;  // ones in [0, i)
  size_t size() const { return n_; }
  void encode(ByteWriter& w) const;
  static RankBits decode(ByteReader& r);

 private:
  size_t n_ = 0;
  std::vector<uint64_t> w_;
  std::vector<uint32_t> cum_;
};

class WaveletMatrix {
 public:
  void build(std::string_view s);
  uint8_t access(size_t i) const;
  size_t rank(uint8_t c, size_t i) const;  // occurrences of c in [0, i)
  uint8_t quantile(size_t lo, size_t hi, size_t k) const;  // k-th smallest byte in [lo, hi)
  void encode(ByteWriter& w) const;
  static WaveletMatrix decode(ByteReader& r, size_t n);

 private:
  RankBits bit_[8];
  size_t zeros_[8] = {};
};

// Index of a collection of documents. Queries report (document, byte offset) pairs.
class FmIndex {
 public:
  struct Hit {
    uint32_t doc, offset;
    auto operator<=>(const Hit&) const = default;
  };
  static void build(ByteWriter& w, const std::vector<std::string>& docs, size_t sample = 16);
  FmIndex() = default;
  explicit FmIndex(Span s);
  size_t count(std::string_view pat) const;
  std::vector<Hit> locate(std::string_view pat) const;  // sorted
  std::string extract(uint32_t doc) const;

 private:
  std::pair<size_t, size_t> range(std::string_view pat) const;
  size_t lf(size_t row, uint8_t c) const { return c_[c] + wm_.rank(c, row); }
  size_t n_ = 0, sample_ = 16;
  WaveletMatrix wm_;
  std::vector<size_t> c_;
  RankBits marked_;
  PackedReader sa_, end_row_;
  EliasFano starts_;
  U32s doc_start_;
};

}  // namespace cc
