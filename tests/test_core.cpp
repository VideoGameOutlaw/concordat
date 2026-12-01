#include <algorithm>
#include <map>
#include <set>

#include "check.hpp"
#include "core/codecs.hpp"
#include "core/json.hpp"
#include "core/rng.hpp"
#include "index/lz.hpp"

using namespace cc;

namespace {
U32s increasing(Rng& r, size_t n, uint32_t gap) {
  U32s v;
  uint64_t x = r.below(gap);
  for (size_t i = 0; i < n && x < UINT32_MAX; i++) {
    v.push_back(uint32_t(x));
    x += 1 + (r.chance(0.3) ? 0 : r.below(gap));
  }
  return v;
}
}  // namespace

TEST(crc32c_known_answers) {
  std::string s = "123456789";
  CHECK(crc32c({reinterpret_cast<const uint8_t*>(s.data()), s.size()}) == 0xE3069283u);
  Bytes zeros(32, 0), ones(32, 0xFF);
  CHECK(crc32c(zeros) == 0x8A9136AAu);
  CHECK(crc32c(ones) == 0x62A8AB43u);
}

TEST(varint_bounds) {
  Rng r(1);
  for (int i = 0; i < 2000; i++) {
    uint64_t v = r.next() >> r.below(64);
    ByteWriter w;
    w.varint(v);
    w.zigzag(int64_t(v));
    ByteReader q(w.out);
    CHECK(q.varint() == v);
    CHECK(q.zigzag() == int64_t(v));
    CHECK(q.done());
    ByteReader cut(Span(w.out).sub(0, 0));
    CHECK_THROWS(cut.varint(), FormatError);
  }
}

TEST(block_codecs_round_trip) {
  Rng r(2);
  for (int t = 0; t < 3000; t++) {
    size_t n = r.below(300);
    U32s v;
    int bits = int(r.below(33));
    for (size_t i = 0; i < n; i++) {
      uint32_t m = bits == 0 ? 0 : uint32_t(r.next()) >> (32 - bits);
      if (r.chance(0.04)) m = uint32_t(r.next());
      v.push_back(m);
    }
    size_t sizes[3], k = 0;
    for (auto c : {BlockCodec::Varint, BlockCodec::Packed, BlockCodec::PFor}) {
      ByteWriter w;
      encode_block_as(w, v, c);
      sizes[k++] = w.size();
      ByteReader q(w.out);
      U32s o;
      decode_block(q, n, o);
      CHECK(o == v && q.done());
    }
    ByteWriter w;
    encode_block(w, v);
    CHECK(w.size() == std::min({sizes[0], sizes[1], sizes[2]}));
  }
}

TEST(packed_random_access) {
  Rng r(3);
  for (int t = 0; t < 400; t++) {
    int bits = int(r.below(65));
    size_t n = r.below(100);
    std::vector<uint64_t> v;
    for (size_t i = 0; i < n; i++) v.push_back(bits == 0 ? 0 : r.next() >> (64 - bits));
    ByteWriter w;
    pack_bits(w, v, bits);
    CHECK(w.size() == PackedReader::bytes(n, bits));
    PackedReader p(w.out, bits, n);
    for (size_t i = 0; i < n; i++) CHECK(p.get(i) == v[i]);
    CHECK_THROWS(p.get(n), FormatError);
  }
}

TEST(elias_fano_access_and_search) {
  Rng r(4);
  for (int t = 0; t < 600; t++) {
    auto v = increasing(r, r.below(700), uint32_t(1 + r.below(t % 3 ? 50 : 100000)));
    ByteWriter w;
    EliasFano::encode(w, v, v.empty() ? 1 : v.back() + 1);
    EliasFano e(w.out);
    U32s o;
    e.decode(o);
    CHECK(o == v);
    for (int k = 0; k < 20 && !v.empty(); k++) {
      size_t i = r.below(v.size());
      CHECK(e.get(i) == v[i]);
      uint32_t x = uint32_t(r.below(uint64_t(v.back()) + 3));
      CHECK(e.lower_bound(x) == size_t(std::lower_bound(v.begin(), v.end(), x) - v.begin()));
    }
  }
}

TEST(partitioned_ef_matches_vector) {
  Rng r(5);
  for (int t = 0; t < 400; t++) {
    U32s v;
    uint32_t x = 0;
    while (v.size() < size_t(t * 3)) {  // clustered: runs, dense stretches and gaps
      size_t len = 1 + r.below(200);
      int mode = int(r.below(3));
      for (size_t k = 0; k < len; k++) {
        v.push_back(x);
        x += mode == 0 ? 1 : mode == 1 ? 1 + uint32_t(r.below(3)) : 1 + uint32_t(r.below(3000));
      }
      x += uint32_t(r.below(10000));
    }
    ByteWriter w;
    PartitionedEF::encode(w, v);
    PartitionedEF e(w.out);
    U32s o;
    e.decode(o);
    CHECK(o == v);
    for (int k = 0; k < 10 && !v.empty(); k++) {
      size_t i = r.below(v.size());
      CHECK(e.get(i) == v[i]);
      uint32_t y = uint32_t(r.below(uint64_t(v.back()) + 3));
      CHECK(e.lower_bound(y) == size_t(std::lower_bound(v.begin(), v.end(), y) - v.begin()));
    }
  }
}

TEST(roaring_against_set) {
  Rng r(6);
  for (int t = 0; t < 60; t++) {
    std::set<uint32_t> a, b;
    uint32_t span = t % 3 == 0 ? 3000 : t % 3 == 1 ? 70000 : 400000;
    size_t n = r.below(t % 4 == 0 ? 12000 : 800);
    for (size_t i = 0; i < n; i++) a.insert(uint32_t(r.below(span)));
    for (size_t i = 0; i < n / 2; i++) b.insert(uint32_t(r.below(span)));
    if (t % 5 == 0) for (uint32_t x = 100; x < 9000; x++) a.insert(x);
    Roaring ra, rb = Roaring::of(U32s(b.begin(), b.end()));
    for (uint32_t x : a) ra.add(x);
    CHECK(ra == Roaring::of(U32s(a.begin(), a.end())));
    CHECK(ra.cardinality() == a.size());
    auto same = [&](const Roaring& x, auto keep) {
      U32s want, got;
      for (uint32_t v = 0; v < std::max(span, 9000u); v++) if (keep(a.count(v) > 0, b.count(v) > 0)) want.push_back(v);
      x.to_vector(got);
      return want == got;
    };
    CHECK(same(Roaring::both(ra, rb), [](bool x, bool y) { return x && y; }));
    CHECK(same(Roaring::either(ra, rb), [](bool x, bool y) { return x || y; }));
    CHECK(same(Roaring::minus(ra, rb), [](bool x, bool y) { return x && !y; }));
    ByteWriter w;
    ra.encode(w);
    ByteReader q(w.out);
    CHECK(Roaring::decode(q) == ra && q.done());
    U32s all(a.begin(), a.end());
    for (int k = 0; k < 50; k++) {
      uint32_t v = uint32_t(r.below(span));
      CHECK(ra.contains(v) == (a.count(v) > 0));
      CHECK(ra.rank(v) == size_t(std::lower_bound(all.begin(), all.end(), v) - all.begin()));
      if (!all.empty()) { size_t i = r.below(all.size()); CHECK(ra.select(i) == all[i]); }
    }
  }
}

TEST(lz_round_trip_and_gain) {
  Rng r(7);
  for (int t = 0; t < 300; t++) {
    std::string s;
    size_t n = r.below(3000);
    while (s.size() < n) {
      if (s.size() > 10 && r.chance(0.3)) s += s.substr(r.below(s.size()), r.below(60));
      else s += char(r.chance(0.5) ? 'a' + r.below(4) : r.below(256));
    }
    ByteWriter w;
    lz_compress(w, s);
    ByteReader q(w.out);
    CHECK(lz_decompress(q, s.size()) == s && q.done());
  }
  std::string rep;
  for (int i = 0; i < 500; i++) rep += "the card catalogue ";
  ByteWriter w;
  lz_compress(w, rep);
  CHECK(w.size() < rep.size() / 50);
  Bytes bad = w.out;
  for (size_t cut = 0; cut < bad.size(); cut++) {
    ByteReader q(Span(bad).sub(0, cut));
    CHECK_THROWS(lz_decompress(q, rep.size()), FormatError);
  }
}

TEST(json_parsing) {
  Json j = Json::parse(R"( {"a": [1, -2.5e3, true, null], "s": "x\u00e9\ud83d\ude00\n", "o": {}} )");
  CHECK(j.get("a")->arr[1].num == -2500);
  CHECK(j.get("s")->str == "x\xc3\xa9\xf0\x9f\x98\x80\n");
  CHECK(Json::parse(j.dump()).dump() == j.dump());
  for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "01", "1.", "\"\\ud800\"", "\"\x01\"", "nul", "[1] x", "1e999", "-"})
    CHECK_THROWS(Json::parse(bad), JsonError);
  std::string deep(100, '[');
  CHECK_THROWS(Json::parse(deep), JsonError);
  try { Json::parse("{\"a\": tru}"); CHECK(false); } catch (const JsonError& e) { CHECK(e.pos == 6); }
  Rng r(8);
  for (int i = 0; i < 1000; i++) {
    double d = std::ldexp(r.unit() - 0.5, int(r.below(100)) - 50);
    CHECK(Json::parse(format_number(d)).num == d);
  }
}
