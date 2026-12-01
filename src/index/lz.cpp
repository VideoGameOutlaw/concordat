#include "index/lz.hpp"

#include <algorithm>
#include <vector>

namespace cc {

void lz_compress(ByteWriter& w, std::string_view s) {
  constexpr size_t kHash = 1 << 15, kMin = 4, kTries = 24;
  std::vector<int32_t> head(kHash, -1), prev(s.size(), -1);
  auto hash = [&](size_t i) {
    uint32_t v = uint32_t(uint8_t(s[i])) | uint32_t(uint8_t(s[i + 1])) << 8 | uint32_t(uint8_t(s[i + 2])) << 16 | uint32_t(uint8_t(s[i + 3])) << 24;
    return v * 2654435761u >> 17;
  };
  auto insert = [&](size_t i) {
    if (i + kMin > s.size()) return;
    uint32_t h = hash(i);
    prev[i] = head[h];
    head[h] = int32_t(i);
  };
  auto find = [&](size_t i, size_t& dist) {
    size_t best = 0;
    if (i + kMin > s.size()) return best;
    size_t tries = kTries;
    for (int32_t j = head[hash(i)]; j >= 0 && tries--; j = prev[size_t(j)]) {
      size_t n = 0;
      while (i + n < s.size() && s[size_t(j) + n] == s[i + n]) n++;
      if (n > best) { best = n; dist = i - size_t(j); }
    }
    return best >= kMin ? best : 0;
  };
  w.varint(s.size());
  size_t lit = 0, i = 0;
  while (i < s.size()) {
    size_t dist = 0, n = find(i, dist);
    insert(i);
    if (n) {
      size_t d2 = 0, n2 = find(i + 1, d2);  // lazy matching
      if (n2 > n + 1) { i++; continue; }
      w.varint(i - lit);
      w.raw(s.data() + lit, i - lit);
      w.varint(n);
      w.varint(dist);
      for (size_t k = 1; k < n; k++) insert(i + k);
      i += n;
      lit = i;
    } else {
      i++;
    }
  }
  if (lit < s.size()) {
    w.varint(s.size() - lit);
    w.raw(s.data() + lit, s.size() - lit);
  }
}

std::string lz_decompress(ByteReader& r, size_t max_size) {
  uint64_t n = r.varint();
  if (n > max_size) throw FormatError("lz size");
  std::string o;
  while (o.size() < n) {
    Span lit = r.blob();
    if (lit.n > n - o.size()) throw FormatError("lz literals");
    o.append(reinterpret_cast<const char*>(lit.p), lit.n);
    if (o.size() == n) break;
    uint64_t len = r.varint(), dist = r.varint();
    if (!dist || dist > o.size() || len > n - o.size() || (!len && !lit.n)) throw FormatError("lz match");
    for (size_t from = o.size() - size_t(dist); len; len--) o += o[from++];
  }
  return o;
}

}  // namespace cc
