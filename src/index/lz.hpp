// LZ77 with a hash-chain matcher: repeated (literal run, literals, match length, distance), all varints.
#pragma once
#include <string>
#include <string_view>

#include "core/bytes.hpp"

namespace cc {

void lz_compress(ByteWriter& w, std::string_view s);
std::string lz_decompress(ByteReader& r, size_t max_size);

}  // namespace cc
