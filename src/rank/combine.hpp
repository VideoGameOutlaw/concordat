// Fusion, query expansion, diversification, link analysis.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "query/search.hpp"

namespace cc {

using Scored = std::vector<std::pair<std::string, double>>;  // best first
Scored reciprocal_rank_fusion(const std::vector<std::vector<std::string>>& runs, double k = 60);
Scored comb_sum(const std::vector<Scored>& runs);  // min-max normalised

// Relevance model RM3: lambda * original + (1 - lambda) * feedback model over the top documents (Dirichlet-smoothed query
// likelihood as document weight). Returns a boosted disjunction.
QPtr rm3(Searcher& s, const std::vector<std::string>& terms, const std::string& field, const std::vector<Hit>& top, size_t expand, double lambda);
std::map<std::string, double> rm3_weights(Searcher& s, const std::vector<std::string>& terms, const std::string& field, const std::vector<Hit>& top, size_t expand, double lambda);
// Rocchio over tf-idf vectors: alpha q + beta mean(relevant) - gamma mean(non-relevant); negative weights dropped.
std::map<std::string, double> rocchio(const std::map<std::string, double>& q, const std::vector<std::map<std::string, double>>& rel,
                                      const std::vector<std::map<std::string, double>>& non, double alpha, double beta, double gamma);
std::map<std::string, double> tfidf_vector(Searcher& s, uint32_t doc, const std::string& field);
double cosine(const std::map<std::string, double>& a, const std::map<std::string, double>& b);

std::vector<size_t> mmr(const std::vector<double>& rel, const std::function<double(size_t, size_t)>& sim, size_t k, double lambda);
std::vector<size_t> xquad(const std::vector<double>& rel, const std::vector<std::vector<double>>& aspect, const std::vector<double>& weight, size_t k, double lambda);

using Graph = std::vector<std::vector<uint32_t>>;  // out-links
std::vector<double> pagerank(const Graph& g, double damping = 0.85, double tol = 1e-12, int* iterations = nullptr);
struct HitsScores { std::vector<double> hub, authority; };
HitsScores hits(const Graph& g, int rounds = 200);

}  // namespace cc
