// Learning to rank: gradient-boosted regression trees trained with LambdaMART, pairwise logistic regression and
// coordinate ascent on a metric.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/bytes.hpp"

namespace cc {

struct RankQuery {
  std::vector<std::vector<double>> x;  // one feature row per document
  std::vector<int> grade;
};
using RankData = std::vector<RankQuery>;

double query_ndcg(const RankQuery& q, const std::vector<double>& score, size_t k);  // ties keep input order

// Pairwise LambdaRank cost: sum over pairs with grade_i > grade_j of |delta nDCG_ij| * log(1 + exp(-(s_i - s_j))), with the
// deltas frozen at the current ranking. lambdas() is minus its gradient, weights() its second derivative (diagonal).
struct Lambda { std::vector<double> grad, hess; };
Lambda lambda_gradients(const RankQuery& q, const std::vector<double>& s);
double lambda_cost(const RankQuery& q, const std::vector<double>& s, const std::vector<double>& frozen_at);

struct Tree {
  struct Node { int feature = -1; double cut = 0; int left = 0, right = 0; double value = 0; };
  std::vector<Node> nodes;
  double predict(const std::vector<double>& x) const;
};

struct GbtConfig { int trees = 60, leaves = 8; size_t min_leaf = 10; double rate = 0.1; double l2 = 1; };

struct Lambdamart {
  GbtConfig cfg;
  std::vector<Tree> trees;
  std::vector<double> history;  // mean training nDCG@10 after each tree
  void train(const RankData& d);
  double predict(const std::vector<double>& x) const;
  double mean_ndcg(const RankData& d, size_t k) const;
  void encode(ByteWriter& w) const;
  static Lambdamart decode(ByteReader& r);
};

// Best-first tree on gradients and second derivatives (Newton leaf values).
Tree fit_tree(const std::vector<std::vector<double>>& x, const std::vector<double>& grad, const std::vector<double>& hess, const GbtConfig& c);

std::vector<double> train_pairwise(const RankData& d, int epochs, double rate, double l2, uint64_t seed);
std::vector<double> coordinate_ascent(const RankData& d, size_t k, int restarts, uint64_t seed);
double linear_ndcg(const RankData& d, const std::vector<double>& w, size_t k);

}  // namespace cc
