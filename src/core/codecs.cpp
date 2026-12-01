#include "core/codecs.hpp"

#include <algorithm>
#include <bit>

namespace cc {

void pack_bits(ByteWriter& w, std::span<const uint64_t> v, int bits) {
  unsigned __int128 acc = 0;
  int have = 0;
  for (uint64_t x : v) {
    acc |= (unsigned __int128)x << have;
    have += bits;
    while (have >= 8) {
      w.u8(uint8_t(acc));
      acc >>= 8;
      have -= 8;
    }
  }
  if (have) w.u8(uint8_t(acc));
}

PackedReader::PackedReader(Span data, int width, size_t n) : s(data), bits(width), count(n) {
  if (width < 0 || width > 64) throw FormatError("bad bit width");
  if (width && n > (SIZE_MAX - 7) / size_t(width)) throw FormatError("packed array too long");
  if (bytes(n, width) > s.n) throw FormatError("packed array truncated");
}

uint64_t PackedReader::get(size_t i) const {
  if (i >= count) throw FormatError("packed index out of range");
  if (!bits) return 0;
  size_t bit = i * size_t(bits), byte = bit / 8;
  int shift = int(bit % 8), need = shift + bits;
  unsigned __int128 acc = 0;
  for (int k = 0; k * 8 < need; k++) acc |= (unsigned __int128)s.p[byte + size_t(k)] << (8 * k);
  acc >>= shift;
  return bits == 64 ? uint64_t(acc) : uint64_t(acc) & ((1ull << bits) - 1);
}

namespace {

size_t varint_len(uint32_t v) { return v < 128 ? 1 : v < 16384 ? 2 : v < 2097152 ? 3 : v < 268435456 ? 4 : 5; }

int block_bits(std::span<const uint32_t> v) {
  uint32_t m = 0;
  for (uint32_t x : v) m |= x;
  return bit_width64(m);
}

// Width minimising the PFor size, and that size.
std::pair<int, size_t> pfor_width(std::span<const uint32_t> v) {
  size_t hist[33] = {};
  for (uint32_t x : v) hist[bit_width64(x)]++;
  std::pair<int, size_t> best{32, SIZE_MAX};
  size_t above = 0;
  for (int b = 32; b >= 0; b--) {
    if (b < 32) above += hist[b + 1];
    if (above > 255) break;
    size_t bytes = 2 + PackedReader::bytes(v.size(), b);
    if (above) {
      size_t prev = 0;
      for (size_t i = 0; i < v.size(); i++)
        if (bit_width64(v[i]) > b) { bytes += varint_len(uint32_t(i - prev)) + varint_len(v[i] >> b); prev = i; }
    }
    if (bytes < best.second) best = {b, bytes};
  }
  return best;
}

}  // namespace

void encode_block_as(ByteWriter& w, std::span<const uint32_t> v, BlockCodec c) {
  w.u8(uint8_t(c));
  if (c == BlockCodec::Varint) {
    for (uint32_t x : v) w.varint(x);
    return;
  }
  int b = c == BlockCodec::Packed ? block_bits(v) : pfor_width(v).first;
  w.u8(uint8_t(b));
  uint64_t mask = (1ull << b) - 1;
  std::vector<uint64_t> low;
  std::vector<size_t> exc;
  for (size_t i = 0; i < v.size(); i++) {
    low.push_back(v[i] & mask);
    if (bit_width64(v[i]) > b) exc.push_back(i);
  }
  if (c == BlockCodec::PFor) w.u8(uint8_t(exc.size()));
  pack_bits(w, low, b);
  size_t prev = 0;
  for (size_t i : exc) {
    w.varint(i - prev);
    w.varint(v[i] >> b);
    prev = i;
  }
}

BlockCodec encode_block(ByteWriter& w, std::span<const uint32_t> v) {
  size_t vb = 0;
  for (uint32_t x : v) vb += varint_len(x);
  size_t pk = 1 + PackedReader::bytes(v.size(), block_bits(v)), pf = pfor_width(v).second;
  BlockCodec c = vb <= pk && vb <= pf ? BlockCodec::Varint : pk <= pf ? BlockCodec::Packed : BlockCodec::PFor;
  encode_block_as(w, v, c);
  return c;
}

void decode_block(ByteReader& r, size_t n, U32s& out) {
  out.resize(n);
  uint8_t c = r.u8();
  if (c == uint8_t(BlockCodec::Varint)) {
    for (auto& x : out) x = r.varint32();
    return;
  }
  if (c > 2) throw FormatError("unknown block codec");
  int b = r.u8();
  if (b > 32) throw FormatError("bad block width");
  size_t exc = c == uint8_t(BlockCodec::PFor) ? r.u8() : 0;
  Span s = r.take(PackedReader::bytes(n, b));
  uint64_t acc = 0, mask = (1ull << b) - 1;
  int have = 0;
  const uint8_t* p = s.p;
  for (auto& x : out) {
    while (have < b) {
      acc |= uint64_t(*p++) << have;
      have += 8;
    }
    x = uint32_t(acc & mask);
    acc >>= b;
    have -= b;
  }
  size_t i = 0;
  for (size_t k = 0; k < exc; k++) {
    i += r.varint32();
    if (i >= n) throw FormatError("exception outside its block");
    uint64_t hi = r.varint();
    if (hi > UINT32_MAX || (hi << b) > UINT32_MAX) throw FormatError("exception too wide");
    out[i] |= uint32_t(hi << b);
  }
}

// --- Elias-Fano ---

void EliasFano::encode(ByteWriter& w, std::span<const uint32_t> v, uint32_t universe) {
  size_t n = v.size();
  uint64_t u = std::max<uint64_t>(universe, n ? uint64_t(v[n - 1]) + 1 : 1);
  int low = n ? std::max(0, bit_width64(u / n) - 1) : 0;
  w.varint(n);
  w.varint(u);
  w.u8(uint8_t(low));
  std::vector<uint64_t> lows;
  std::vector<uint64_t> high((n + (u >> low)) / 64 + 1, 0);
  U32s samples;
  for (size_t i = 0; i < n; i++) {
    lows.push_back(v[i] & ((1ull << low) - 1));
    size_t at = (v[i] >> low) + i;
    high[at / 64] |= 1ull << (at % 64);
    if (i % 64 == 0) samples.push_back(uint32_t(at));
  }
  pack_bits(w, lows, low);
  w.varint(high.size());
  for (uint64_t x : high) w.u64(x);
  for (uint32_t x : samples) w.u32(x);
}

void EliasFano::open(Span s) {
  ByteReader r(s);
  n_ = size_t(r.varint());
  uint64_t u = r.varint();
  if (u > (1ull << 32) || n_ > u) throw FormatError("elias-fano header");
  universe_ = uint32_t(u - 1);
  low_ = r.u8();
  if (low_ > 31) throw FormatError("elias-fano width");
  lows_ = PackedReader(r.take(PackedReader::bytes(n_, low_)), low_, n_);
  words_ = r.count(8);
  high_ = r.take(words_ * 8);
  samples_ = r.take((n_ + 63) / 64 * 4);
  size_t ones = 0;
  for (size_t i = 0; i < words_; i++) ones += size_t(std::popcount(word(i)));
  if (ones != n_) throw FormatError("elias-fano high bits");
}

uint64_t EliasFano::word(size_t i) const {
  if (i >= words_) throw FormatError("elias-fano word");
  uint64_t v = 0;
  for (int k = 0; k < 8; k++) v |= uint64_t(high_.p[i * 8 + size_t(k)]) << (8 * k);
  return v;
}

size_t EliasFano::select1(size_t i) const {
  size_t at = load32(samples_, i / 64), left = i % 64, w = at / 64;
  uint64_t x = word(w) & (~0ull << (at % 64));
  for (;;) {
    size_t c = size_t(std::popcount(x));
    if (left < c) break;
    left -= c;
    x = word(++w);
  }
  while (left--) x &= x - 1;
  return w * 64 + size_t(std::countr_zero(x));
}

uint32_t EliasFano::get(size_t i) const {
  if (i >= n_) throw FormatError("elias-fano index");
  return uint32_t((select1(i) - i) << low_ | lows_.get(i));
}

size_t EliasFano::lower_bound(uint32_t x) const {
  size_t lo = 0, hi = n_;
  while (lo < hi) {
    size_t m = (lo + hi) / 2;
    if (get(m) >= x) hi = m; else lo = m + 1;
  }
  return lo;
}

void EliasFano::decode(U32s& out) const {
  out.clear();
  size_t i = 0;
  for (size_t w = 0; w < words_; w++)
    for (uint64_t x = word(w); x; x &= x - 1) {
      size_t at = w * 64 + size_t(std::countr_zero(x));
      out.push_back(uint32_t((at - i) << low_ | lows_.get(i)));
      i++;
    }
}

// --- Partitioned Elias-Fano ---

void PartitionedEF::encode(ByteWriter& w, std::span<const uint32_t> v) {
  w.varint(v.size());
  ByteWriter last, offs, data;
  uint32_t base = 0;
  for (size_t i = 0; i < v.size(); i += kChunk) {
    size_t m = std::min(kChunk, v.size() - i);
    offs.u32(uint32_t(data.size()));
    uint32_t end = v[i + m - 1], span = end - base;
    ByteWriter ef;
    U32s rel;
    for (size_t k = 0; k < m; k++) rel.push_back(v[i + k] - base);
    EliasFano::encode(ef, rel, span + 1);
    if (span + 1 == m) {
      data.u8(0);
    } else if (span / 8 + 1 < ef.size()) {
      data.u8(1);
      Bytes bm(span / 8 + 1, 0);
      for (uint32_t x : rel) bm[x / 8] |= uint8_t(1u << (x % 8));
      data.raw(bm);
    } else {
      data.u8(2);
      data.raw(ef.out);
    }
    last.u32(end);
    base = end + 1;
  }
  w.raw(last.out);
  w.raw(offs.out);
  w.raw(data.out);
}

PartitionedEF::PartitionedEF(Span s) {
  ByteReader r(s);
  n_ = r.varint32();
  chunks_ = (n_ + kChunk - 1) / kChunk;
  last_ = r.take(chunks_ * 4);
  offs_ = r.take(chunks_ * 4);
  data_ = r.take(r.left());
}

void PartitionedEF::chunk(size_t c, U32s& out) const {
  uint32_t base = c ? load32(last_, c - 1) + 1 : 0, end = load32(last_, c);
  size_t off = load32(offs_, c), stop = c + 1 < chunks_ ? load32(offs_, c + 1) : data_.n;
  if (stop < off) throw FormatError("partition offsets");
  ByteReader r(data_.sub(off, stop - off));
  size_t m = std::min(kChunk, n_ - c * kChunk);
  out.clear();
  if (end < base) throw FormatError("partition bounds");
  uint32_t span = end - base;
  switch (r.u8()) {
    case 0:
      if (span + 1 != m) throw FormatError("partition run");
      for (size_t i = 0; i < m; i++) out.push_back(base + uint32_t(i));
      break;
    case 1: {
      Span b = r.take(span / 8 + 1);
      for (uint32_t x = 0; x <= span; x++)
        if (b.p[x / 8] >> (x % 8) & 1) out.push_back(base + x);
      break;
    }
    case 2: {
      EliasFano ef(r.take(r.left()));
      ef.decode(out);
      for (auto& x : out) x += base;
      break;
    }
    default: throw FormatError("partition tag");
  }
  if (out.size() != m) throw FormatError("partition size");
}

uint32_t PartitionedEF::get(size_t i) const {
  if (i >= n_) throw FormatError("partition index");
  U32s v;
  chunk(i / kChunk, v);
  return v[i % kChunk];
}

size_t PartitionedEF::lower_bound(uint32_t x) const {
  size_t lo = 0, hi = chunks_;
  while (lo < hi) {
    size_t m = (lo + hi) / 2;
    if (load32(last_, m) >= x) hi = m; else lo = m + 1;
  }
  if (lo == chunks_) return n_;
  U32s v;
  chunk(lo, v);
  return lo * kChunk + size_t(std::lower_bound(v.begin(), v.end(), x) - v.begin());
}

void PartitionedEF::decode(U32s& out) const {
  U32s v;
  out.clear();
  for (size_t c = 0; c < chunks_; c++) {
    chunk(c, v);
    out.insert(out.end(), v.begin(), v.end());
  }
}

// --- Roaring ---

bool Roaring::Box::has(uint16_t v) const {
  if (dense) return bits[v / 64] >> (v % 64) & 1;
  return std::binary_search(list.begin(), list.end(), v);
}

void Roaring::Box::put(uint16_t v) {
  if (has(v)) return;
  count++;
  if (dense) bits[v / 64] |= 1ull << (v % 64);
  else list.insert(std::lower_bound(list.begin(), list.end(), v), v);
  fit();
}

void Roaring::Box::fit() {
  if (!dense && count > 4096) {
    bits.assign(1024, 0);
    for (uint16_t v : list) bits[v / 64] |= 1ull << (v % 64);
    list.clear();
    dense = true;
  }
}

void Roaring::Box::each(std::vector<uint16_t>& out) const {
  out.clear();
  if (!dense) { out = list; return; }
  for (size_t w = 0; w < 1024; w++)
    for (uint64_t x = bits[w]; x; x &= x - 1) out.push_back(uint16_t(w * 64 + size_t(std::countr_zero(x))));
}

const Roaring::Box* Roaring::find(uint16_t key) const {
  auto it = std::lower_bound(boxes_.begin(), boxes_.end(), key, [](const Box& b, uint16_t k) { return b.key < k; });
  return it != boxes_.end() && it->key == key ? &*it : nullptr;
}

Roaring::Box Roaring::of_list(uint16_t key, const std::vector<uint16_t>& v) {
  Box b;
  b.key = key;
  b.list = v;
  b.count = uint32_t(v.size());
  b.fit();
  return b;
}

void Roaring::add(uint32_t v) {
  uint16_t key = uint16_t(v >> 16);
  auto it = std::lower_bound(boxes_.begin(), boxes_.end(), key, [](const Box& b, uint16_t k) { return b.key < k; });
  if (it == boxes_.end() || it->key != key) {
    it = boxes_.insert(it, Box{});
    it->key = key;
  }
  it->put(uint16_t(v));
}

bool Roaring::contains(uint32_t v) const {
  const Box* b = find(uint16_t(v >> 16));
  return b && b->has(uint16_t(v));
}

size_t Roaring::cardinality() const {
  size_t n = 0;
  for (auto& b : boxes_) n += b.count;
  return n;
}

void Roaring::to_vector(U32s& out) const {
  out.clear();
  std::vector<uint16_t> v;
  for (auto& b : boxes_) {
    b.each(v);
    for (uint16_t x : v) out.push_back(uint32_t(b.key) << 16 | x);
  }
}

size_t Roaring::rank(uint32_t v) const {
  size_t n = 0;
  for (auto& b : boxes_) {
    if (b.key < v >> 16) n += b.count;
    else if (b.key == v >> 16) {
      uint16_t lo = uint16_t(v);
      if (!b.dense) n += size_t(std::lower_bound(b.list.begin(), b.list.end(), lo) - b.list.begin());
      else {
        for (size_t w = 0; w < lo / 64u; w++) n += size_t(std::popcount(b.bits[w]));
        if (lo % 64) n += size_t(std::popcount(b.bits[lo / 64] & ((1ull << (lo % 64)) - 1)));
      }
    }
  }
  return n;
}

uint32_t Roaring::select(size_t i) const {
  std::vector<uint16_t> v;
  for (auto& b : boxes_) {
    if (i < b.count) {
      b.each(v);
      return uint32_t(b.key) << 16 | v[i];
    }
    i -= b.count;
  }
  throw FormatError("select outside the bitmap");
}

Roaring Roaring::of(std::span<const uint32_t> v) {
  Roaring r;
  std::vector<uint16_t> cur;
  for (size_t i = 0; i < v.size(); i++) {
    cur.push_back(uint16_t(v[i]));
    if (i + 1 == v.size() || v[i + 1] >> 16 != v[i] >> 16) {
      r.boxes_.push_back(of_list(uint16_t(v[i] >> 16), cur));
      cur.clear();
    }
  }
  return r;
}

template <class F>
Roaring Roaring::merge(const Roaring& a, const Roaring& b, F keep) {
  Roaring r;
  size_t i = 0, j = 0;
  std::vector<uint16_t> x, y, o;
  while (i < a.boxes_.size() || j < b.boxes_.size()) {
    uint32_t ka = i < a.boxes_.size() ? a.boxes_[i].key : 70000, kb = j < b.boxes_.size() ? b.boxes_[j].key : 70000;
    uint32_t k = std::min(ka, kb);
    x.clear();
    y.clear();
    if (ka == k) a.boxes_[i++].each(x);
    if (kb == k) b.boxes_[j++].each(y);
    o.clear();
    size_t p = 0, q = 0;
    while (p < x.size() || q < y.size()) {
      bool ia = p < x.size() && (q >= y.size() || x[p] <= y[q]), ib = q < y.size() && (p >= x.size() || y[q] <= x[p]);
      uint16_t v = ia ? x[p] : y[q];
      if (keep(ia, ib)) o.push_back(v);
      p += ia;
      q += ib;
    }
    if (!o.empty()) r.boxes_.push_back(of_list(uint16_t(k), o));
  }
  return r;
}

Roaring Roaring::both(const Roaring& a, const Roaring& b) { return merge(a, b, [](bool x, bool y) { return x && y; }); }
Roaring Roaring::either(const Roaring& a, const Roaring& b) { return merge(a, b, [](bool x, bool y) { return x || y; }); }
Roaring Roaring::minus(const Roaring& a, const Roaring& b) { return merge(a, b, [](bool x, bool y) { return x && !y; }); }

void Roaring::encode(ByteWriter& w) const {
  w.varint(boxes_.size());
  std::vector<uint16_t> v;
  for (auto& b : boxes_) {
    b.each(v);
    size_t runs = 0;
    for (size_t i = 0; i < v.size(); i++) runs += !i || v[i] != v[i - 1] + 1;
    size_t as_list = 2 * v.size(), as_run = 4 * runs;
    uint8_t tag = as_run < as_list && as_run < 8192 ? 2 : as_list <= 8192 ? 0 : 1;
    w.u8(uint8_t(b.key));
    w.u8(uint8_t(b.key >> 8));
    w.u8(tag);
    w.varint(v.size());
    auto u16 = [&](uint32_t x) { w.u8(uint8_t(x)); w.u8(uint8_t(x >> 8)); };
    if (tag == 0) for (uint16_t x : v) u16(x);
    if (tag == 1) {
      std::vector<uint64_t> bm(1024, 0);
      for (uint16_t x : v) bm[x / 64] |= 1ull << (x % 64);
      for (uint64_t x : bm) w.u64(x);
    }
    if (tag == 2) {
      w.varint(runs);
      for (size_t i = 0; i < v.size();) {
        size_t j = i;
        while (j + 1 < v.size() && v[j + 1] == v[j] + 1) j++;
        u16(v[i]);
        u16(uint32_t(j - i));
        i = j + 1;
      }
    }
  }
}

Roaring Roaring::decode(ByteReader& r) {
  Roaring out;
  size_t n = r.count(4);
  int prev = -1;
  auto u16 = [&] { uint32_t lo = r.u8(); return lo | uint32_t(r.u8()) << 8; };
  for (size_t i = 0; i < n; i++) {
    int key = int(u16());
    if (key <= prev) throw FormatError("bitmap keys out of order");
    prev = key;
    uint8_t tag = r.u8();
    size_t c = size_t(r.varint());
    if (!c || c > 65536) throw FormatError("bitmap container size");
    std::vector<uint16_t> v;
    if (tag == 0) {
      for (size_t k = 0; k < c; k++) v.push_back(uint16_t(u16()));
    } else if (tag == 1) {
      for (size_t w = 0; w < 1024; w++)
        for (uint64_t x = r.u64(); x; x &= x - 1) v.push_back(uint16_t(w * 64 + size_t(std::countr_zero(x))));
    } else if (tag == 2) {
      size_t runs = r.count(4);
      for (size_t k = 0; k < runs; k++) {
        uint32_t s = u16(), len = u16();
        if (s + len > 65535 || v.size() + len + 1 > 65536) throw FormatError("bitmap run");
        for (uint32_t x = s; x <= s + len; x++) v.push_back(uint16_t(x));
      }
    } else throw FormatError("bitmap container tag");
    if (v.size() != c) throw FormatError("bitmap container count");
    for (size_t k = 1; k < c; k++) if (v[k] <= v[k - 1]) throw FormatError("bitmap container order");
    out.boxes_.push_back(of_list(uint16_t(key), v));
  }
  return out;
}

bool Roaring::operator==(const Roaring& o) const {
  U32s a, b;
  to_vector(a);
  o.to_vector(b);
  return a == b;
}

}  // namespace cc
