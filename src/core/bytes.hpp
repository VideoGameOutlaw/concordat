// Bounds-checked little-endian byte streams. Every reader of on-disk data goes through ByteReader, which throws
// FormatError instead of reading past the end; that is what makes corrupted files detectable rather than fatal.
#pragma once
#include <bit>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cc {

using Bytes = std::vector<uint8_t>;

struct FormatError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Span {
  const uint8_t* p = nullptr;
  size_t n = 0;
  Span() = default;
  Span(const uint8_t* q, size_t m) : p(q), n(m) {}
  Span(const Bytes& b) : p(b.data()), n(b.size()) {}
  Span sub(size_t off, size_t len) const {
    if (off > n || len > n - off) throw FormatError("section outside its container");
    return {p + off, len};
  }
};

class ByteWriter {
 public:
  Bytes out;
  size_t size() const { return out.size(); }
  void u8(uint8_t v) { out.push_back(v); }
  void u32(uint32_t v) {
    for (int i = 0; i < 4; i++) out.push_back(uint8_t(v >> (8 * i)));
  }
  void u64(uint64_t v) {
    for (int i = 0; i < 8; i++) out.push_back(uint8_t(v >> (8 * i)));
  }
  void f64(double d) { u64(std::bit_cast<uint64_t>(d)); }
  void f32(float d) { u32(std::bit_cast<uint32_t>(d)); }
  void varint(uint64_t v) {
    while (v >= 0x80) {
      out.push_back(uint8_t(v | 0x80));
      v >>= 7;
    }
    out.push_back(uint8_t(v));
  }
  void zigzag(int64_t v) { varint((uint64_t(v) << 1) ^ uint64_t(v >> 63)); }
  void raw(const void* p, size_t n) {
    auto* b = static_cast<const uint8_t*>(p);
    out.insert(out.end(), b, b + n);
  }
  void raw(Span s) { raw(s.p, s.n); }
  void blob(Span s) {
    varint(s.n);
    raw(s);
  }
  void str(std::string_view s) {
    varint(s.size());
    raw(s.data(), s.size());
  }
};

class ByteReader {
 public:
  ByteReader() = default;
  explicit ByteReader(Span s, size_t at = 0) : s_(s), at_(at) {
    if (at > s.n) throw FormatError("offset outside its section");
  }
  size_t pos() const { return at_; }
  size_t left() const { return s_.n - at_; }
  bool done() const { return at_ == s_.n; }
  uint8_t u8() {
    need(1);
    return s_.p[at_++];
  }
  uint32_t u32() {
    need(4);
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= uint32_t(s_.p[at_ + i]) << (8 * i);
    at_ += 4;
    return v;
  }
  uint64_t u64() {
    uint64_t lo = u32();
    return lo | uint64_t(u32()) << 32;
  }
  double f64() { return std::bit_cast<double>(u64()); }
  float f32() { return std::bit_cast<float>(u32()); }
  uint64_t varint() {
    uint64_t v = 0;
    for (int sh = 0; sh < 64; sh += 7) {
      uint8_t b = u8();
      v |= uint64_t(b & 0x7f) << sh;
      if (!(b & 0x80)) return v;
    }
    throw FormatError("varint longer than ten bytes");
  }
  uint32_t varint32() {
    uint64_t v = varint();
    if (v > UINT32_MAX) throw FormatError("varint does not fit 32 bits");
    return uint32_t(v);
  }
  int64_t zigzag() {
    uint64_t v = varint();
    return int64_t(v >> 1) ^ -int64_t(v & 1);
  }
  // A count that will be used to size an allocation: each element takes at least min_bytes of what is left.
  size_t count(size_t min_bytes = 1) {
    uint64_t v = varint();
    if (v > left() / (min_bytes ? min_bytes : 1)) throw FormatError("count larger than its section");
    return size_t(v);
  }
  Span take(size_t n) {
    need(n);
    Span r{s_.p + at_, n};
    at_ += n;
    return r;
  }
  Span blob() { return take(size_t(varint())); }
  std::string str() {
    Span b = blob();
    return std::string(reinterpret_cast<const char*>(b.p), b.n);
  }

 private:
  void need(size_t n) const {
    if (n > s_.n - at_) throw FormatError("read past the end of a section");
  }
  Span s_;
  size_t at_ = 0;
};

inline uint32_t load32(Span s, size_t index) {
  if (index >= s.n / 4) throw FormatError("table index outside its section");
  const uint8_t* q = s.p + index * 4;
  return uint32_t(q[0]) | uint32_t(q[1]) << 8 | uint32_t(q[2]) << 16 | uint32_t(q[3]) << 24;
}

uint32_t crc32c(Span s, uint32_t seed = 0);

}  // namespace cc
