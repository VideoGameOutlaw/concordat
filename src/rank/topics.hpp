// Latent models over a document-term count matrix: LSI (own SVD), pLSI (EM) and LDA (collapsed Gibbs sampling).
#pragma once
#include <cstdint>
#include <vector>

namespace cc {

using Matrix = std::vector<std::vector<double>>;  // row major

struct Svd { Matrix u, v; std::vector<double> s; };  // a = u diag(s) v^T, singular values descending
Svd svd(Matrix a);                                   // one-sided Jacobi
Svd truncated_svd(const Matrix& a, size_t k, int power, uint64_t seed);  // randomised range finder, then Jacobi
double frobenius(const Matrix& a);

struct Plsi {
  Matrix doc_topic, topic_word;
  std::vector<double> history;  // log-likelihood per iteration, non-decreasing
};
Plsi plsi(const Matrix& counts, size_t topics, int rounds, uint64_t seed);

using Docs = std::vector<std::vector<uint32_t>>;  // word ids per document
struct Lda {
  size_t topics, words;
  double alpha, beta;
  std::vector<std::vector<uint32_t>> z;
  Matrix doc_topic, topic_word;  // counts
  std::vector<double> topic_total;
  Lda(const Docs& d, size_t topics, size_t words, double alpha, double beta, uint64_t seed);
  void sweep(const Docs& d, struct LdaRng& r);
  double phi(size_t topic, size_t word) const;
  double theta(size_t doc, size_t topic) const;
};
struct LdaRng { uint64_t state; };
// log P(words, assignment): the full Dirichlet-multinomial joint.
double lda_log_joint(const Docs& d, const std::vector<std::vector<uint32_t>>& z, size_t topics, size_t words, double alpha, double beta);

}  // namespace cc
