#include <algorithm>
#include <numeric>
#include <set>

#include "check.hpp"
#include "core/generate.hpp"
#include "rank/combine.hpp"
#include "rank/eval.hpp"
#include "rank/learn.hpp"
#include "rank/neardup.hpp"
#include "rank/topics.hpp"

using namespace cc;

TEST(metrics_by_hand) {
  Grades g{{"a", 3}, {"b", 0}, {"c", 2}, {"d", 1}, {"e", 0}};
  Run r{"b", "a", "x", "c"};
  CHECK_NEAR(precision_at(r, g, 4), 0.5, 1e-12);
  CHECK_NEAR(precision_at(r, g, 10), 0.2, 1e-12);
  CHECK_NEAR(recall_at(r, g, 4), 2.0 / 3, 1e-12);
  CHECK_NEAR(reciprocal_rank(r, g), 0.5, 1e-12);
  CHECK_NEAR(average_precision(r, g), (1.0 / 2 + 2.0 / 4) / 3, 1e-12);
  CHECK_NEAR(dcg(r, g, 4), 7 / std::log2(3.0) + 3 / std::log2(5.0), 1e-12);
  CHECK_NEAR(ndcg(r, g, 4), (7 / std::log2(3.0) + 3 / std::log2(5.0)) / (7 + 3 / std::log2(3.0) + 1 / std::log2(4.0)), 1e-12);
  CHECK_NEAR(err({"a", "c"}, g, 2, 4), 7.0 / 16 + (9.0 / 16) * (3.0 / 16) / 2, 1e-12);
  CHECK_NEAR(rbp(r, g, 0.5), 0.5 * 0.5 + 0.5 * 0.125, 1e-12);
  CHECK(ndcg({}, g, 5) == 0 && average_precision(r, {}) == 0);
  CHECK_NEAR(alpha_ndcg({"p", "q"}, {{"p", {1}}, {"q", {1}}, {"s", {2}}}, 0.5, 2), (1 + 0.5 / std::log2(3.0)) / (1 + 1 / std::log2(3.0)), 1e-12);
  // Student t with 2 degrees of freedom has a closed form; the beta function is checked against it.
  for (double t : {0.1, 1.0, 2.0, 5.0}) CHECK_NEAR(incomplete_beta(1, 0.5, 2 / (2 + t * t)), 1 - t / std::sqrt(2 + t * t), 1e-12);
  CHECK_NEAR(incomplete_beta(2, 3, 0.4), 0.5248, 1e-12);
  std::vector<double> a{0.5, 0.7, 0.9, 0.4, 0.8}, b{0.4, 0.5, 0.9, 0.5, 0.5};
  CHECK_NEAR(paired_t(a, b).statistic, 0.1 / std::sqrt(0.025 / 5), 1e-9);
  CHECK(paired_t(a, a).p == 1);
  // Signed ranks 1..5 all positive: two of 32 sign patterns are as extreme.
  CHECK_NEAR(wilcoxon({1, 2, 3, 4, 5}, {0.9, 1.8, 2.7, 3.6, 4.5}).p, 2.0 / 32, 1e-12);
  CHECK_NEAR(randomization({1, 2, 3}, {0, 0, 0}, 0, 1).p, 2.0 / 8, 1e-12);
  // Type I error: p-values under the null are roughly uniform.
  Rng rng(41);
  int rej[3] = {};
  for (int t = 0; t < 400; t++) {
    std::vector<double> x, y;
    for (int i = 0; i < 14; i++) { x.push_back(rng.normal()); y.push_back(rng.normal()); }
    rej[0] += paired_t(x, y).p < 0.05;
    rej[1] += wilcoxon(x, y).p < 0.05;
    rej[2] += randomization(x, y, 0, 1).p < 0.05;
  }
  for (int k : rej) CHECK_MSG(k > 5 && k < 40, std::to_string(k));
}

TEST(lambdamart_gradients_and_learning) {
  Rng r(42);
  for (int t = 0; t < 200; t++) {
    RankQuery q;
    std::vector<double> s;
    for (size_t n = 2 + r.below(10); n; n--) { q.x.push_back({r.unit()}); q.grade.push_back(int(r.below(4))); s.push_back(r.normal()); }
    Lambda l = lambda_gradients(q, s);
    for (size_t i = 0; i < s.size(); i++) {
      auto up = s, dn = s;
      const double h = 1e-5;
      up[i] += h;
      dn[i] -= h;
      double c0 = lambda_cost(q, s, s), cu = lambda_cost(q, up, s), cd = lambda_cost(q, dn, s);
      CHECK_NEAR(-l.grad[i], (cu - cd) / (2 * h), 1e-8);
      const double h2 = 1e-3;
      up[i] = s[i] + h2;
      dn[i] = s[i] - h2;
      CHECK_NEAR(l.hess[i], (lambda_cost(q, up, s) - 2 * c0 + lambda_cost(q, dn, s)) / (h2 * h2), 1e-5);
    }
    CHECK_NEAR(std::accumulate(l.grad.begin(), l.grad.end(), 0.0), 0, 1e-12);
  }
  // A tree's first split against every split, tried.
  for (int t = 0; t < 60; t++) {
    std::vector<std::vector<double>> x;
    std::vector<double> g, h;
    for (int i = 0; i < 30; i++) { x.push_back({double(r.below(8)), r.unit(), double(r.below(3))}); g.push_back(r.normal()); h.push_back(r.unit()); }
    GbtConfig c{1, 2, 3, 0.1, 1};
    Tree tr = fit_tree(x, g, h, c);
    double best = 0;
    for (size_t f = 0; f < 3; f++)
      for (int cut = 0; cut < 30; cut++) {
        double lg = 0, lh = 0, rg = 0, rh = 0;
        size_t nl = 0;
        for (int i = 0; i < 30; i++) if (x[size_t(i)][f] <= x[size_t(cut)][f]) { lg += g[size_t(i)]; lh += h[size_t(i)]; nl++; } else { rg += g[size_t(i)]; rh += h[size_t(i)]; }
        if (nl < 3 || 30 - nl < 3) continue;
        best = std::max(best, lg * lg / (lh + 1) + rg * rg / (rh + 1) - (lg + rg) * (lg + rg) / (lh + rh + 1));
      }
    double lg = 0, lh = 0, rg = 0, rh = 0;
    if (tr.nodes[0].feature < 0) { CHECK(best < 1e-9); continue; }
    for (int i = 0; i < 30; i++) if (x[size_t(i)][size_t(tr.nodes[0].feature)] <= tr.nodes[0].cut) { lg += g[size_t(i)]; lh += h[size_t(i)]; } else { rg += g[size_t(i)]; rh += h[size_t(i)]; }
    CHECK_NEAR(lg * lg / (lh + 1) + rg * rg / (rh + 1) - (lg + rg) * (lg + rg) / (lh + rh + 1), best, 1e-9);
  }
  // A non-linear target: trees learn it, a linear model cannot.
  auto make = [&](size_t n) {
    RankData d;
    for (size_t q = 0; q < n; q++) {
      RankQuery rq;
      for (int i = 0; i < 20; i++) {
        std::vector<double> x{r.unit(), r.unit(), r.unit()};
        double v = (x[0] > 0.5) != (x[1] > 0.5) ? 2 + x[2] : x[2] * 0.5;
        rq.x.push_back(x);
        rq.grade.push_back(int(std::min(3.0, v)));
      }
      d.push_back(rq);
    }
    return d;
  };
  RankData train = make(60), test = make(40);
  Lambdamart m;
  m.train(train);
  double tree = m.mean_ndcg(test, 10);
  auto lw = coordinate_ascent(train, 10, 3, 7);
  auto pw = train_pairwise(train, 20, 0.05, 1e-4, 7);
  double lin = linear_ndcg(test, lw, 10), pair = linear_ndcg(test, pw, 10);
  std::printf("       held-out nDCG@10: lambdamart %.3f, coordinate ascent %.3f, pairwise %.3f\n", tree, lin, pair);
  CHECK(tree > 0.95 && tree > lin + 0.1 && tree > pair + 0.1);
  CHECK(m.history.back() > m.history.front());
  ByteWriter w;
  m.encode(w);
  ByteReader rd(w.out);
  Lambdamart m2 = Lambdamart::decode(rd);
  for (auto& x : test[0].x) CHECK(m2.predict(x) == m.predict(x));
  // Coordinate ascent never does worse than its starting point on the training metric.
  CHECK(linear_ndcg(train, lw, 10) >= linear_ndcg(train, {1 / 3.0, 1 / 3.0, 1 / 3.0}, 10));
}

TEST(fusion_diversity_expansion) {
  auto f = reciprocal_rank_fusion({{"a", "b", "c"}, {"c", "a"}}, 60);
  CHECK(f[0].first == "a" && f[1].first == "c" && f[2].first == "b");
  CHECK_NEAR(f[0].second, 1.0 / 61 + 1.0 / 62, 1e-15);
  auto c = comb_sum({{{"a", 10}, {"b", 5}, {"c", 0}}, {{"b", 2}, {"a", 1}}});
  CHECK(c[0].first == "b" && c[0].second == 1.5 && c[1].second == 1.0);
  // MMR against re-evaluating the definition from scratch at every step.
  Rng r(43);
  for (int t = 0; t < 100; t++) {
    size_t n = 3 + r.below(8);
    std::vector<double> rel;
    std::vector<std::vector<double>> sim(n, std::vector<double>(n)), asp(n, std::vector<double>(3));
    for (size_t i = 0; i < n; i++) { rel.push_back(r.unit()); for (size_t j = 0; j <= i; j++) sim[i][j] = sim[j][i] = r.unit(); for (auto& x : asp[i]) x = r.unit(); }
    double la = r.unit();
    auto got = mmr(rel, [&](size_t i, size_t j) { return sim[i][j]; }, n, la);
    auto xq = xquad(rel, asp, {0.5, 0.3, 0.2}, n, la);
    std::set<size_t> used;
    double prod[3] = {1, 1, 1};
    for (size_t k = 0; k < n; k++) {
      auto score = [&](size_t i) { double m = 0; for (size_t j : used) m = std::max(m, sim[i][j]); return la * rel[i] - (1 - la) * m; };
      for (size_t i = 0; i < n; i++) if (!used.count(i)) CHECK(score(got[k]) >= score(i));
      used.insert(got[k]);
    }
    used.clear();
    for (size_t k = 0; k < n; k++) {
      auto score = [&](size_t i) { double d = 0; for (size_t a = 0; a < 3; a++) d += std::vector<double>{0.5, 0.3, 0.2}[a] * asp[i][a] * prod[a]; return (1 - la) * rel[i] + la * d; };
      for (size_t i = 0; i < n; i++) if (!used.count(i)) CHECK(score(xq[k]) >= score(i) - 1e-12);
      used.insert(xq[k]);
      for (size_t a = 0; a < 3; a++) prod[a] *= 1 - asp[xq[k]][a];
    }
  }
  auto ro = rocchio({{"a", 1}, {"b", 1}}, {{{"a", 2}, {"c", 4}}, {{"c", 2}}}, {{{"b", 8}}}, 1, 0.5, 0.25);
  CHECK(ro.size() == 2 && ro["a"] == 1.5 && ro["c"] == 1.5);
  // RM3: weights form a distribution, the original terms keep at least lambda, and topical terms appear.
  Index ix(std::make_shared<SimDirectory>());
  for (auto& d : generate_library({300, 5, 0, 40, false})) ix.put(d);
  ix.flush();
  auto snap = ix.snapshot();
  Searcher s(snap);
  auto q = parse_query("body:tide", snap->cfg);
  auto top = s.search(q, 10);
  auto w = rm3_weights(s, {"tide"}, "body", top, 20, 0.6);
  double sum = 0;
  for (auto& [t, x] : w) sum += x;
  CHECK_NEAR(sum, 1, 1e-9);
  CHECK(w["tide"] >= 0.6);
  CHECK(s.all(rm3(s, {"tide"}, "body", top, 20, 0.6)).size() > s.all(q).size());
}

TEST(link_analysis) {
  // Two pages pointing at each other and one at the first: solved by hand.
  Graph g{{1}, {0}, {0}};
  double d = 0.85, c = 0.15 / 3;
  auto p = pagerank(g);
  // p2 = c; p0 = c + d(p1 + p2); p1 = c + d p0
  double p0 = (c + d * (c + c)) / (1 - d * d);
  CHECK_NEAR(p[2], c, 1e-12);
  CHECK_NEAR(p[0], p0, 1e-10);
  CHECK_NEAR(p[1], c + d * p0, 1e-10);
  // Against a dense linear solve by many plain iterations from a different start, dangling pages included.
  auto big = generate_links(300, 3);
  auto a = pagerank(big, 0.85, 1e-14);
  double s = 0, worst = 0;
  for (double x : a) s += x;
  CHECK_NEAR(s, 1, 1e-9);
  std::vector<double> nx(300, 0);
  for (size_t i = 0; i < 300; i++) {
    if (big[i].empty()) for (auto& x : nx) x += 0.85 * a[i] / 300;
    for (uint32_t j : big[i]) nx[j] += 0.85 * a[i] / double(big[i].size());
  }
  for (size_t i = 0; i < 300; i++) worst = std::max(worst, std::fabs(nx[i] + 0.15 / 300 - a[i]));
  CHECK(worst < 1e-12);
  auto h = hits(Graph{{2, 3}, {2}, {}, {}});
  CHECK_NEAR(h.authority[2] / h.authority[3], (1 + std::sqrt(5.0)) / 2, 1e-9);  // the golden ratio, by hand
  CHECK_NEAR(h.hub[0] / h.hub[1], (1 + std::sqrt(5.0)) / 2, 1e-9);
}

TEST(clicks_and_interleaving) {
  Rng r(44);
  std::vector<double> ex{0.95, 0.7, 0.5, 0.3, 0.2};
  Grades g{{"a", 3}, {"b", 2}, {"c", 1}, {"d", 0}, {"e", 0}};
  std::vector<Session> s;
  std::vector<std::string> docs{"a", "b", "c", "d", "e"};
  for (int i = 0; i < 20000; i++) {
    Run shown = docs;
    for (size_t k = 4; k; k--) std::swap(shown[k], shown[r.below(k + 1)]);
    s.push_back({"q", shown, click_pbm(shown, g, ex, 3, r)});
  }
  auto m10 = fit_pbm(s, 5, 10), m = fit_pbm(s, 5, 200);
  CHECK(pbm_log_likelihood(s, m) >= pbm_log_likelihood(s, m10));
  for (size_t i = 1; i < 5; i++) CHECK_NEAR(m.examine[i] / m.examine[0], ex[i] / ex[0], 0.06);  // identifiable up to scale
  CHECK(m.attract["q/a"] > m.attract["q/b"] && m.attract["q/b"] > m.attract["q/c"] && m.attract["q/c"] > m.attract["q/d"]);
  // Interleaving finds the better ranking and is fair between equals.
  int win = 0, fair = 0, n = 2000;
  for (int i = 0; i < n; i++) {
    auto il = team_draft({"a", "b", "c", "d"}, {"e", "d", "c", "b"}, 4, r);
    win += interleave_winner(il, click_cascade(il.shown, g, 3, 0.1, r));
    auto il2 = team_draft({"a", "b", "c", "d"}, {"a", "b", "c", "d"}, 4, r);
    CHECK(std::set<std::string>(il2.shown.begin(), il2.shown.end()).size() == 4);
    fair += interleave_winner(il2, click_cascade(il2.shown, g, 3, 0.1, r));
  }
  CHECK_MSG(win > n / 4, std::to_string(win));
  CHECK_MSG(std::abs(fair) < n / 12, std::to_string(fair));
}

TEST(svd_and_plsi) {
  Rng r(45);
  for (int t = 0; t < 30; t++) {
    size_t m = 1 + r.below(8), n = 1 + r.below(8);
    Matrix a(m, std::vector<double>(n));
    for (auto& row : a) for (auto& x : row) x = r.normal();
    Svd s = svd(a);
    double e = 0;
    for (size_t i = 0; i < m; i++)
      for (size_t j = 0; j < n; j++) {
        double x = 0;
        for (size_t k = 0; k < s.s.size(); k++) x += s.u[i][k] * s.s[k] * s.v[j][k];
        e = std::max(e, std::fabs(x - a[i][j]));
      }
    CHECK(e < 1e-11 && std::is_sorted(s.s.rbegin(), s.s.rend()));
    for (size_t p = 0; p < s.s.size(); p++)
      for (size_t q = 0; q <= p; q++) { double d = 0; for (auto& row : s.v) d += row[p] * row[q]; CHECK_NEAR(d, p == q ? 1 : 0, 1e-11); }
  }
  // Eckart-Young: the truncation error is the tail of the spectrum, and the randomised method gets close to it.
  Matrix a(40, std::vector<double>(30));
  for (size_t i = 0; i < 40; i++) for (size_t j = 0; j < 30; j++) a[i][j] = (i % 4 == j % 4 ? 3 : 0) + (i / 10 == j / 10 ? 2 : 0) + 0.1 * r.normal();
  Svd full = svd(a), tr = truncated_svd(a, 6, 4, 9);
  for (size_t k = 0; k < 6; k++) CHECK_NEAR(tr.s[k], full.s[k], 1e-6 * full.s[0]);
  Matrix res = a;
  for (size_t i = 0; i < 40; i++) for (size_t j = 0; j < 30; j++) for (size_t k = 0; k < 6; k++) res[i][j] -= tr.u[i][k] * tr.s[k] * tr.v[j][k];
  double tail = 0;
  for (size_t k = 6; k < full.s.size(); k++) tail += full.s[k] * full.s[k];
  CHECK(frobenius(res) < std::sqrt(tail) * 1.01 + 1e-9);
  Plsi p = plsi(a, 4, 5, 3);
  Matrix c(20, std::vector<double>(12, 0));
  for (size_t i = 0; i < 20; i++) for (size_t k = 0; k < 40; k++) c[i][(i % 2) * 6 + r.below(6)]++;
  p = plsi(c, 2, 120, 5);
  for (size_t i = 1; i < p.history.size(); i++) CHECK(p.history[i] >= p.history[i - 1] - 1e-9);
  for (size_t i = 0; i < 20; i++) CHECK((p.doc_topic[i][0] > 0.5) == (p.doc_topic[i % 2][0] > 0.5));
}

TEST(lda_against_enumeration) {
  // Seven tokens, two topics: all 128 assignments can be listed. Gibbs marginals must match the exact posterior.
  Docs d{{0, 0, 1}, {1, 2, 2, 0}};
  const size_t k = 2, v = 3;
  const double a = 0.7, b = 0.4;
  std::vector<std::vector<uint32_t>> z{{0, 0, 0}, {0, 0, 0, 0}};
  std::vector<double> lp;
  for (uint32_t m = 0; m < 128; m++) {
    for (size_t i = 0; i < 7; i++) (i < 3 ? z[0][i] : z[1][i - 3]) = m >> i & 1;
    lp.push_back(lda_log_joint(d, z, k, v, a, b));
  }
  double mx = *std::max_element(lp.begin(), lp.end()), sum = 0;
  for (double& x : lp) sum += x = std::exp(x - mx);
  double same[7][7] = {}, got[7][7] = {};  // P(tokens i and j share a topic): free of label switching
  for (uint32_t m = 0; m < 128; m++) for (int i = 0; i < 7; i++) for (int j = 0; j < 7; j++) if ((m >> i & 1) == (m >> j & 1)) same[i][j] += lp[m] / sum;
  Lda l(d, k, v, a, b, 3);
  LdaRng g{99};
  const int n = int(scaled(120000));
  for (int s = 0; s < n; s++) {
    l.sweep(d, g);
    uint32_t t[7];
    for (size_t i = 0; i < 7; i++) t[i] = i < 3 ? l.z[0][i] : l.z[1][i - 3];
    for (int i = 0; i < 7; i++) for (int j = 0; j < 7; j++) got[i][j] += t[i] == t[j];
  }
  double worst = 0;
  for (int i = 0; i < 7; i++) for (int j = 0; j < 7; j++) worst = std::max(worst, std::fabs(got[i][j] / n - same[i][j]));
  CHECK_MSG(worst < 0.012 * std::max(1.0, std::sqrt(120000.0 / n)), std::to_string(worst));
  double ph = 0;
  for (size_t w = 0; w < v; w++) ph += l.phi(0, w);
  CHECK_NEAR(ph, 1, 1e-12);
  CHECK_NEAR(l.theta(0, 0) + l.theta(0, 1), 1, 1e-12);
  // Two planted topics are recovered.
  Rng r(46);
  Docs big;
  for (int i = 0; i < 60; i++) { big.emplace_back(); for (int w = 0; w < 30; w++) big.back().push_back(uint32_t((i % 2) * 10 + r.below(10))); }
  Lda m(big, 2, 20, 0.5, 0.1, 5);
  for (int s = 0; s < 200; s++) m.sweep(big, g);
  for (size_t i = 0; i < 60; i++) CHECK((m.theta(i, 0) > 0.5) == (m.theta(i % 2, 0) > 0.5) && std::fabs(m.theta(i, 0) - 0.5) > 0.3);
}

TEST(near_duplicates) {
  Rng r(47);
  double sq = 0;
  int n = 0;
  for (int t = 0; t < 200; t++) {
    std::set<uint64_t> a, b;
    for (int i = 0; i < 200; i++) { uint64_t x = r.next(); if (r.chance(0.7)) a.insert(x); if (r.chance(0.7)) b.insert(x); }
    double e = minhash_estimate(minhash(a, 256), minhash(b, 256)) - jaccard(a, b);
    sq += e * e;
    n++;
  }
  CHECK_MSG(std::sqrt(sq / n) < 0.035, std::to_string(std::sqrt(sq / n)));  // theory: sqrt(J(1-J)/256) is about 0.031
  // Winnowing guarantee: every shared substring of length w + k - 1 leaves a shared fingerprint.
  for (int t = 0; t < 300; t++) {
    const size_t k = 5, w = 4;
    auto rnd = [&](size_t len) { std::string s; while (len--) s += char('a' + r.below(4)); return s; };
    std::string shared = rnd(w + k - 1 + r.below(5)), x = rnd(r.below(40)) + shared + rnd(r.below(40)), y = rnd(r.below(40)) + shared + rnd(r.below(40));
    std::set<uint64_t> fx;
    for (auto& p : winnow(x, k, w)) fx.insert(p.hash);
    bool hit = false;
    for (auto& p : winnow(y, k, w)) hit |= fx.count(p.hash) > 0;
    CHECK(hit);
  }
  std::string longer;
  for (int i = 0; i < 20000; i++) longer += char('a' + r.below(26));
  CHECK_NEAR(double(winnow(longer, 5, 4).size()) / 20000, 2.0 / 5, 0.01);  // expected density 2 / (w + 1) on random text
  std::vector<std::string> doc;
  for (int i = 0; i < 120; i++) doc.push_back("w" + std::to_string(r.below(500)));
  auto near = doc;
  near[50] = "changed";
  std::vector<std::string> far;
  for (int i = 0; i < 120; i++) far.push_back("z" + std::to_string(r.below(500)));
  CHECK(hamming(simhash(doc), simhash(near)) < 12 && hamming(simhash(doc), simhash(far)) > 18);
  auto sig = [](auto& d) { return minhash(shingles(d, 2), 64); };
  auto pairs = lsh_pairs({sig(doc), sig(far), sig(near)}, 16);
  CHECK((pairs == std::vector<std::pair<uint32_t, uint32_t>>{{0, 2}}));
}
