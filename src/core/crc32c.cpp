#include <array>

#include "core/bytes.hpp"
#if defined(__SSE4_2__)
#include <nmmintrin.h>
#endif

namespace cc {

uint32_t crc32c(Span s, uint32_t seed) {
  uint32_t c = ~seed;
#if defined(__SSE4_2__)
  for (size_t i = 0; i < s.n; i++) c = _mm_crc32_u8(c, s.p[i]);
#else
  static const auto table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t v = i;
      for (int b = 0; b < 8; b++) v = (v >> 1) ^ (v & 1 ? 0x82F63B78u : 0u);
      t[i] = v;
    }
    return t;
  }();
  for (size_t i = 0; i < s.n; i++) c = table[(c ^ s.p[i]) & 0xff] ^ (c >> 8);
#endif
  return ~c;
}

}  // namespace cc
