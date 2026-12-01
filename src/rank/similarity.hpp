// Term-weighting models. Each maps (frequency in the document, document length) to a non-negative contribution.
#pragma once
#include <optional>
#include <string>

#include "index/segment.hpp"

namespace cc {

struct TermStats {
  double docs = 0;     // documents in the collection
  double df = 0, cf = 0;
  double total = 0;    // tokens in the field over the collection
  double avg_len = 1;  // total / documents that have the field
};

struct SimConfig {
  enum Model { BM25, BM25Plus, BM25L, TfIdf, Dirichlet, JelinekMercer, InL2, PL2 } model = BM25;
  double k1 = 1.2, b = 0.75, delta = 1.0, mu = 1000, lambda = 0.4, c = 1.0;
  static std::optional<SimConfig> named(const std::string& n);
  // Monotone models grow with frequency and shrink with length, so (freq, len) frontiers bound their scores.
  bool monotone() const { return model != PL2; }
};
extern const char* const kModelNames[8];

class Similarity {
 public:
  Similarity() = default;
  Similarity(const SimConfig& c, const TermStats& t, double boost = 1);
  double score(double freq, double len) const;
  double bound(const Impacts& im) const;  // infinite for non-monotone models
  std::string describe(double freq, double len) const;

 private:
  SimConfig c_;
  TermStats t_;
  double boost_ = 1, idf_ = 0, p_ = 0;
};

}  // namespace cc
