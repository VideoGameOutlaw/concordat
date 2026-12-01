// Integer codecs. All lists hold 32-bit values; sorted codecs take strictly increasing lists.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "core/bytes.hpp"

namespace cc {

using U32s = std::vector<uint32_t>;

// Fixed-width packing, least significant bit first. `bits` in 0..64.
void pack_bits(ByteWriter& w, std::span<const uint64_t> v, int bits);
struct PackedReader {
  Span s;
  int bits = 0;
  size_t count = 0;
  PackedReader() = default;
  PackedReader(Span data, int width, size_t n);
  uint64_t get(size_t i) const;
  static size_t bytes(size_t n, int width) { return (n * size_t(width) + 7) / 8; }
};
inline int bit_width64(uint64_t v) { return v ? 64 - __builtin_clzll(v) : 0; }

// Block codecs (any u32 values, up to 2^16 of them). encode_block picks the smallest of the three and tags it.
enum class BlockCodec : uint8_t { Varint = 0, Packed = 1, PFor = 2 };
void encode_block_as(ByteWriter& w, std::span<const uint32_t> v, BlockCodec c);
BlockCodec encode_block(ByteWriter& w, std::span<const uint32_t> v);
void decode_block(ByteReader& r, size_t n, U32s& out);

// Elias-Fano over a strictly increasing list: random access and next-greater-or-equal without full decoding.
class EliasFano {
 public:
  static void encode(ByteWriter& w, std::span<const uint32_t> v, uint32_t universe);
  EliasFano() = default;
  explicit EliasFano(Span s) { open(s); }
  void open(Span s);
  size_t size() const { return n_; }
  uint32_t get(size_t i) const;
  size_t lower_bound(uint32_t x) const;  // first index whose value is >= x
  void decode(U32s& out) const;

 private:
  size_t select1(size_t i) const;
  uint64_t word(size_t i) const;
  size_t n_ = 0, words_ = 0;
  uint32_t universe_ = 0;
  int low_ = 0;
  PackedReader lows_;
  Span high_, samples_;
};

// Partitioned Elias-Fano: 128-value chunks, each stored as a run, a bitmap or EF, whichever is smallest.
class PartitionedEF {
 public:
  static constexpr size_t kChunk = 128;
  static void encode(ByteWriter& w, std::span<const uint32_t> v);
  PartitionedEF() = default;
  explicit PartitionedEF(Span s);
  size_t size() const { return n_; }
  uint32_t get(size_t i) const;
  size_t lower_bound(uint32_t x) const;
  void decode(U32s& out) const;

 private:
  void chunk(size_t c, U32s& out) const;
  size_t n_ = 0, chunks_ = 0;
  Span last_, offs_, data_;
};

// Roaring bitmap: 2^16-value containers stored as sorted arrays, bitmaps or runs.
class Roaring {
 public:
  void add(uint32_t v);
  bool contains(uint32_t v) const;
  size_t cardinality() const;
  void to_vector(U32s& out) const;
  size_t rank(uint32_t v) const;          // members < v
  uint32_t select(size_t i) const;        // i-th smallest member
  static Roaring of(std::span<const uint32_t> v);
  static Roaring both(const Roaring& a, const Roaring& b);
  static Roaring either(const Roaring& a, const Roaring& b);
  static Roaring minus(const Roaring& a, const Roaring& b);
  void encode(ByteWriter& w) const;
  static Roaring decode(ByteReader& r);
  bool operator==(const Roaring& o) const;

 private:
  struct Box {
    uint16_t key = 0;
    bool dense = false;
    uint32_t count = 0;
    std::vector<uint16_t> list;
    std::vector<uint64_t> bits;
    bool has(uint16_t v) const;
    void put(uint16_t v);
    void fit();
    void each(std::vector<uint16_t>& out) const;
  };
  const Box* find(uint16_t key) const;
  static Box of_list(uint16_t key, const std::vector<uint16_t>& v);
  template <class F> static Roaring merge(const Roaring& a, const Roaring& b, F keep);
  std::vector<Box> boxes_;
};

}  // namespace cc
