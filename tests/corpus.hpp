// Random corpora and random queries over a tiny alphabet, so that everything collides.
#pragma once
#include "core/rng.hpp"
#include "index/index.hpp"

struct CorpusOptions {
  size_t docs = 120;
  int vocab = 24;
  bool trigrams = false, fm = false, children = true;
  size_t erase = 10;
  size_t flush_every = 40;
  size_t merges = 1;
  size_t max_len = 24;
};
cc::Json random_doc(cc::Rng& r, size_t n, int vocab, const std::string& parent, size_t max_len = 24);
std::unique_ptr<cc::Index> random_index(cc::Rng& r, const CorpusOptions& o, std::shared_ptr<cc::Directory> dir = nullptr);
std::string random_word(cc::Rng& r, int vocab);
// A query string in the query language. `depth` bounds nesting.
std::string random_query(cc::Rng& r, int vocab, int depth);
