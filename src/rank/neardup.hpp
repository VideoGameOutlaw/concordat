// Near-duplicate detection: shingles, MinHash with banding, SimHash and winnowing.
#pragma once
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace cc {

std::set<uint64_t> shingles(const std::vector<std::string>& words, size_t n);
double jaccard(const std::set<uint64_t>& a, const std::set<uint64_t>& b);

std::vector<uint64_t> minhash(const std::set<uint64_t>& s, size_t k, uint64_t seed = 1);
double minhash_estimate(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b);
// Pairs whose signatures agree on every row of some band.
std::vector<std::pair<uint32_t, uint32_t>> lsh_pairs(const std::vector<std::vector<uint64_t>>& sig, size_t bands);

uint64_t simhash(const std::vector<std::string>& words);
int hamming(uint64_t a, uint64_t b);

struct Fingerprint { uint64_t hash; uint32_t pos; };
// Rightmost minimum of every window of w consecutive k-gram hashes: any shared substring of length w + k - 1 is caught.
std::vector<Fingerprint> winnow(std::string_view text, size_t k, size_t w);

}  // namespace cc
