// Retrieval metrics over graded judgements, significance tests, click models and interleaving.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/rng.hpp"

namespace cc {

using Grades = std::map<std::string, int>;        // document to grade (0 = judged not relevant)
using Run = std::vector<std::string>;             // ranked documents

double precision_at(const Run& r, const Grades& g, size_t k);
double recall_at(const Run& r, const Grades& g, size_t k);
double reciprocal_rank(const Run& r, const Grades& g);
double average_precision(const Run& r, const Grades& g);
double dcg(const Run& r, const Grades& g, size_t k);   // gain 2^grade - 1, discount log2(rank + 1)
double ndcg(const Run& r, const Grades& g, size_t k);
double err(const Run& r, const Grades& g, size_t k, int max_grade);
double rbp(const Run& r, const Grades& g, double p);
double alpha_ndcg(const Run& r, const std::map<std::string, std::vector<int>>& topics, double alpha, size_t k);

struct Test { double statistic, p; };
Test paired_t(const std::vector<double>& a, const std::vector<double>& b);
Test wilcoxon(const std::vector<double>& a, const std::vector<double>& b);              // exact up to 25 pairs without ties, else normal
Test randomization(const std::vector<double>& a, const std::vector<double>& b, int rounds, uint64_t seed);  // exact up to 16 pairs
double incomplete_beta(double a, double b, double x);

// Position-based clicks: P(click) = examine(rank) * attract(doc).
struct PositionModel {
  std::vector<double> examine;
  std::map<std::string, double> attract;
};
struct Session { std::string query; Run shown; std::vector<bool> click; };
std::vector<bool> click_pbm(const Run& shown, const Grades& g, const std::vector<double>& examine, int max_grade, Rng& r);
std::vector<bool> click_cascade(const Run& shown, const Grades& g, int max_grade, double leave, Rng& r);
PositionModel fit_pbm(const std::vector<Session>& s, size_t ranks, int rounds);  // EM; keys are query + '/' + doc
double pbm_log_likelihood(const std::vector<Session>& s, const PositionModel& m);

struct Interleaved { Run shown; std::vector<int> team; };
Interleaved team_draft(const Run& a, const Run& b, size_t k, Rng& r);
int interleave_winner(const Interleaved& i, const std::vector<bool>& click);  // +1 a, -1 b, 0 tie

}  // namespace cc
