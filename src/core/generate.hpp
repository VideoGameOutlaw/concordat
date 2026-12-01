// The generated library: catalogue records with grammar-written titles and Markov-flavoured abstracts, places, years,
// subjects, small embeddings and citation links. Everything is a function of the seed.
#pragma once
#include <cstdint>
#include <vector>

#include "core/json.hpp"

namespace cc {

struct LibraryOptions {
  size_t docs = 1000;
  uint64_t seed = 1;
  size_t dim = 8;        // embedding size, 0 for none
  size_t words = 40;     // mean abstract length
  bool notes = false;    // add child records ("parent" set) with readers' notes
};
std::vector<Json> generate_library(const LibraryOptions& o);
std::vector<std::vector<uint32_t>> generate_links(size_t n, uint64_t seed);  // preferential attachment
// Judged queries over a generated library: topic words, graded by subject and word overlap.
struct JudgedQuery { std::string id, text; std::vector<std::pair<std::string, int>> grades; };
std::vector<JudgedQuery> generate_judgements(const std::vector<Json>& lib, size_t n, uint64_t seed);

}  // namespace cc
