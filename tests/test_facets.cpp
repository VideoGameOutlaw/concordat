#include <algorithm>
#include <set>

#include "check.hpp"
#include "core/generate.hpp"
#include "corpus.hpp"
#include "oracle.hpp"
#include "query/assist.hpp"
#include "query/facets.hpp"

using namespace cc;

TEST(hyperloglog_error) {
  Rng r(31);
  double sq = 0;
  int n = 0, outside = 0;
  for (size_t card : {10, 100, 1000, 5000, 20000, 100000}) {
    for (int t = 0; t < 40; t++) {
      HyperLogLog h(12), a(12), b(12);
      uint64_t salt = r.next();
      for (size_t i = 0; i < card; i++) {
        uint64_t x = mix64(salt + i * 0x9E3779B97F4A7C15ull);
        h.add(x);
        h.add(x);
        (i % 2 ? a : b).add(x);
      }
      a.merge(b);
      CHECK(a.estimate() == h.estimate());
      double e = h.estimate() / double(card) - 1;
      sq += e * e;
      n++;
      outside += std::fabs(e) > 3 * h.standard_error();
    }
  }
  std::printf("       hll p=12: rms error %.4f, published standard error 0.01625\n", std::sqrt(sq / n));
  CHECK(std::sqrt(sq / n) < 0.01625 * 1.3);
  CHECK(outside <= n / 50);
}

TEST(tdigest_error) {
  Rng r(32);
  double worst_mid = 0, worst_tail = 0, clumped = 0;
  for (int dist = 0; dist < 4; dist++) {
    TDigest a, b;
    std::vector<double> v;
    for (int i = 0; i < 20000; i++) {
      double x = dist == 0 ? r.unit() : dist == 1 ? r.normal() : dist == 2 ? -std::log(1 - r.unit()) : double(r.below(50)) + r.unit() * 1e-3;
      v.push_back(x);
      (i % 3 ? a : b).add(x);
    }
    a.merge(b);
    std::sort(v.begin(), v.end());
    CHECK(a.centroids() <= 110);
    CHECK(a.quantile(0) == v.front() && a.quantile(1) == v.back());
    double prev = v.front();
    for (double q : {0.001, 0.01, 0.05, 0.25, 0.5, 0.75, 0.95, 0.99, 0.999}) {
      double x = a.quantile(q);
      double rank = double(std::lower_bound(v.begin(), v.end(), x) - v.begin()) / double(v.size());
      // The last distribution is fifty narrow clumps; interpolation inside and between clumps costs rank accuracy there.
      double& w = dist == 3 ? clumped : q < 0.02 || q > 0.98 ? worst_tail : worst_mid;
      w = std::max(w, std::fabs(rank - q));
      CHECK(x >= prev);
      prev = x;
      CHECK(std::fabs(a.cdf(x) - q) < 0.005);
    }
  }
  std::printf("       t-digest 100: worst rank error %.4f in the middle, %.5f in the tails, %.4f on clumped data\n", worst_mid, worst_tail, clumped);
  CHECK(worst_mid < 0.012 && worst_tail < 0.002 && clumped < 0.015);
  TDigest one;
  one.add(5);
  CHECK(one.quantile(0.5) == 5);
}

TEST(aggregations_against_scan) {
  Rng r(33);
  for (int t = 0; t < 30; t++) {
    CorpusOptions o;
    o.docs = 100 + r.below(100);
    auto ix = random_index(r, o);
    auto snap = ix->snapshot();
    Oracle oracle(*snap, {});
    QPtr q = parse_query(random_query(r, o.vocab, 1), snap->cfg);
    std::vector<uint32_t> docs;
    for (auto& h : oracle.all(q)) docs.push_back(h.doc);
    std::map<uint32_t, const OracleDoc*> by;
    for (auto& d : oracle.docs()) by[d.doc] = &d;
    Json a = aggregate(*snap, docs, Json::parse(R"({"tags":{"terms":{"field":"tag","size":3},"aggs":{"s":{"stats":{"field":"num"}}}},
      "h":{"histogram":{"field":"num","interval":7}},"r":{"ranges":{"field":"num","edges":[-10,0,10,100]}},"c":{"cardinality":{"field":"tag"}},
      "g":{"geo_grid":{"field":"loc","cells":36}},"p":{"percentiles":{"field":"num","percents":[0,50,100]}}})"));
    std::map<std::string, std::vector<double>> tags;
    std::map<std::string, size_t> tagn;
    std::map<double, size_t> hist, rng;
    std::vector<double> nums;
    size_t missing = 0, geo = 0;
    for (uint32_t d : docs) {
      auto& x = *by[d];
      if (!x.keys.count("tag")) missing++;
      else for (auto& k : x.keys.at("tag")) { tagn[k]++; if (x.num.count("num")) tags[k].push_back(x.num.at("num")); }
      if (x.num.count("num")) {
        double v = x.num.at("num");
        nums.push_back(v);
        hist[std::floor(v / 7) * 7]++;
        if (v >= -10 && v < 0) rng[-10]++; else if (v >= 0 && v < 10) rng[0]++; else if (v >= 10 && v < 100) rng[10]++;
      }
      geo += x.geo.count("loc");
    }
    std::vector<std::pair<std::string, size_t>> want(tagn.begin(), tagn.end());
    std::stable_sort(want.begin(), want.end(), [](auto& x, auto& y) { return x.second > y.second; });
    auto& b = a.get("tags")->get("buckets")->arr;
    CHECK(b.size() == std::min<size_t>(3, want.size()));
    size_t other = 0;
    for (size_t i = 0; i < want.size(); i++) {
      if (i >= 3) { other += want[i].second; continue; }
      CHECK(b[i].get("key")->str == want[i].first && size_t(b[i].get("count")->num) == want[i].second);
      auto& v = tags[want[i].first];
      const Json& s = *b[i].get("aggs")->get("s");
      double sum = 0;
      for (double x : v) sum += x;
      CHECK(size_t(s.get("count")->num) == v.size());
      if (!v.empty()) { CHECK_NEAR(s.get("sum")->num, sum, 1e-9); CHECK(s.get("min")->num == *std::min_element(v.begin(), v.end())); }
    }
    CHECK(size_t(a.get("tags")->get("other")->num) == other && size_t(a.get("tags")->get("missing")->num) == missing);
    auto& hb = a.get("h")->get("buckets")->arr;
    CHECK(hb.size() == hist.size());
    for (auto& x : hb) CHECK(size_t(x.get("count")->num) == hist[x.get("key")->num]);
    for (auto& x : a.get("r")->get("buckets")->arr) CHECK(size_t(x.get("count")->num) == rng[x.get("key")->num]);
    CHECK_NEAR(a.get("c")->get("value")->num, double(tagn.size()), 0.1);
    size_t cells = 0;
    for (auto& x : a.get("g")->get("buckets")->arr) cells += size_t(x.get("count")->num);
    CHECK(cells == geo);
    if (!nums.empty()) CHECK(a.get("p")->get("100")->num == *std::max_element(nums.begin(), nums.end()));
    // Sorting: missing last, then value, then document; paging by last document.
    std::vector<Hit> hits = oracle.all(q);
    auto keys = parse_sort("num:desc,tag");
    auto got = sort_hits(*snap, hits, keys, 1000);
    auto rank = [&](const Hit& h) {
      auto& x = *by[h.doc];
      return std::tuple(x.num.count("num") ? 0 : 1, x.num.count("num") ? -x.num.at("num") : 0, x.keys.count("tag") ? 0 : 1, x.keys.count("tag") ? x.keys.at("tag")[0] : std::string(), h.doc);
    };
    std::sort(hits.begin(), hits.end(), [&](auto& x, auto& y) { return rank(x) < rank(y); });
    CHECK(got == hits);
    if (got.size() > 4) {
      auto page = sort_hits(*snap, hits, keys, 3, got[1].doc);
      CHECK(std::equal(page.begin(), page.end(), got.begin() + 2));
    }
    auto top = oracle.top(q, 1000);
    auto col = collapse_hits(*snap, top, "tag", 1000);
    std::set<std::string> seen;
    std::vector<Hit> cw;
    for (auto& h : top) { auto& x = *by[h.doc]; if (!x.keys.count("tag") || seen.insert(x.keys.at("tag")[0]).second) cw.push_back(h); }
    CHECK(col == cw);
  }
  Json dates = Json::object();
  Index ix(std::make_shared<SimDirectory>());
  for (int m = 1; m <= 12; m++) { Json d = Json::object(); d.set("id", "m" + std::to_string(m)).set("when", *parse_date("1999-" + std::string(m < 10 ? "0" : "") + std::to_string(m) + "-28")); ix.put(d); }
  ix.flush();
  Json a = aggregate(*ix.snapshot(), {0, 1, 2, 11}, Json::parse(R"({"d":{"date_histogram":{"field":"when","interval":"month"}}})"));
  CHECK(a.get("d")->get("buckets")->arr.size() == 4 && a.get("d")->get("buckets")->arr[3].get("key")->str == "1999-12");
  for (const char* bad : {R"({"x":{}})", R"({"x":{"terms":{"field":"nope"}}})", R"({"x":{"terms":{"field":"when"}}})", R"({"x":{"histogram":{"field":"when"}}})", R"({"x":{"what":{"field":"when"}}})", "[]"})
    CHECK_THROWS(aggregate(*ix.snapshot(), {0}, Json::parse(bad)), IndexError);
}

TEST(highlight_and_snippets) {
  Index ix(std::make_shared<SimDirectory>());
  Json d = Json::object();
  d.set("id", "a").set("body", "The keeper of cards kept the card index. Cards in a drawer, a card index again, and a lone keeper.");
  ix.put(d);
  ix.flush();
  auto snap = ix.snapshot();
  Searcher s(snap);
  auto marked = [&](const char* q) {
    std::string o;
    std::string text = d.get("body")->str;
    for (auto& m : highlight(s, parse_query(q, snap->cfg), 0, "body")) o += (o.empty() ? "" : "|") + text.substr(m.begin, m.end - m.begin);
    return o;
  };
  CHECK(marked("keeper") == "keeper|keeper");
  CHECK(marked("\"card index\"") == "card|index|card|index");
  CHECK(marked("\"keeper cards\"~1") == "keeper|cards");
  CHECK(marked("draw*") == "drawer");
  CHECK(marked("keepr~1 -drawer") == "keeper|keeper");
  CHECK(marked("near(lone, keeper, 0)") == "lone|keeper");
  CHECK(marked("sub(\"lone k\")") == "lone k");
  CHECK(snippet("one two three four five six seven", {{14, 18}}, 12, "[", "]").find("[four]") != std::string::npos);
  CHECK(snippet("a b", {}, 50) == "a b");
  CHECK(snippet("alpha beta gamma delta", {{0, 5}, {17, 22}}, 11, "[", "]") == "[alpha] beta ...");
  Rng r(34);
  for (int t = 0; t < 500; t++) {  // a snippet with its marks removed is a piece of the text, near the width asked for
    std::string text;
    for (size_t n = 1 + r.below(30); n; n--) text += (text.empty() ? "" : " ") + random_word(r, 30);
    std::vector<Mark> m;
    for (auto& w : Analyzer({AnalyzerConfig::None, false, true}).analyze(text)) if (r.chance(0.2)) m.push_back({w.begin, w.end});
    size_t width = 15 + r.below(60);
    std::string sn = snippet(text, m, width, "", "");
    bool head = sn.rfind("... ", 0) == 0;
    if (head) sn = sn.substr(4);
    if (sn.size() > 4 && sn.substr(sn.size() - 4) == " ...") sn.resize(sn.size() - 4);
    CHECK(text.find(sn) != std::string::npos);
    CHECK(sn.size() <= width + 2);
    if (!m.empty()) { bool any = false; for (auto& x : m) any |= sn.find(text.substr(x.begin, x.end - x.begin)) != std::string::npos; CHECK(any); }
  }
}

TEST(suggest_correct_more_like_this) {
  Rng r(35);
  std::map<std::string, uint64_t> w;
  for (int i = 0; i < 400; i++) { std::string s; for (size_t n = 1 + r.below(7); n; n--) s += char('a' + r.below(4)); w[s] = r.below(1000); }
  Suggester sg(w);
  for (int t = 0; t < 200; t++) {
    std::string pre;
    for (size_t n = r.below(3); n; n--) pre += char('a' + r.below(4));
    std::vector<std::pair<int64_t, std::string>> want;
    for (auto& [k, v] : w) if (k.compare(0, pre.size(), pre) == 0) want.push_back({-int64_t(v), k});
    std::sort(want.begin(), want.end());
    auto got = sg.complete(pre, 5);
    CHECK(got.size() == std::min<size_t>(5, want.size()));
    for (size_t i = 0; i < got.size(); i++) CHECK(got[i].text == want[i].second && int64_t(got[i].weight) == -want[i].first);
  }
  Suggester dict({{"library", 100}, {"liberty", 60}, {"catalogue", 80}, {"card", 90}, {"cart", 5}, {"reading", 50}});
  CHECK(dict.correct("libary", 1)[0].first == "library");
  CHECK(dict.correct("cattalogue", 1)[0].first == "catalogue");
  CHECK(dict.correct("raeding", 1)[0].first == "reading");
  CHECK(dict.correct("carf", 1)[0].first == "card");
  CHECK(dict.correct("zzzzzz", 3).empty());
  // Candidates are exactly the dictionary words within two edits.
  for (int t = 0; t < 100; t++) {
    std::string q;
    for (size_t n = 1 + r.below(6); n; n--) q += char('a' + r.below(5));
    std::set<std::string> want, got;
    for (auto& [k, v] : w) if (osa_distance(std::u32string(k.begin(), k.end()), std::u32string(q.begin(), q.end())) <= 2) want.insert(k);
    for (auto& [k, s] : sg.correct(q, 10000)) got.insert(k);
    CHECK(got == want);
  }
  Index ix(std::make_shared<SimDirectory>());
  for (auto& d : generate_library({200, 4, 0, 40, false})) ix.put(d);
  ix.flush();
  auto snap = ix.snapshot();
  Searcher s(snap);
  size_t same = 0;
  FieldReader fr{*snap};
  for (uint32_t d = 0; d < 40; d++) {
    auto h = s.search(more_like_this(s, d, "body"), 3);
    for (auto& x : h) { CHECK(x.doc != d); same += fr.keywords("subject", x.doc)[0] == fr.keywords("subject", d)[0]; }
  }
  CHECK_MSG(same > 70, std::to_string(same) + " of 120 share the subject");  // ten subjects: chance is about 12
}

TEST(percolator_against_running_everything) {
  Rng r(36);
  CorpusOptions o;
  o.docs = 1;
  o.erase = 0;
  auto ix = random_index(r, o);
  Config cfg = ix->config();
  Percolator p(cfg);
  std::vector<std::string> qs;
  while (qs.size() < 300) {
    std::string q = random_query(r, 24, 1);
    if (q.find("has") != std::string::npos || q.find("knn") != std::string::npos) { CHECK_THROWS(p.add("x", q.find("has") != std::string::npos ? "haschild(body:a)" : "knn(vec,[1,2,3],2)"), QueryError); continue; }
    p.add(std::to_string(qs.size()), q);
    qs.push_back(q);
  }
  size_t cand = 0, total = 0;
  for (int t = 0; t < 120; t++) {
    Json d = random_doc(r, 1000, 24, "", 12);
    size_t c = 0;
    auto got = p.match(d, &c);
    cand += c;
    total += qs.size();
    Index one(std::make_shared<SimDirectory>(), cfg);
    one.put(d);
    one.flush();
    auto snap = one.snapshot();
    std::vector<std::string> want;
    for (size_t i = 0; i < qs.size(); i++) if (Searcher(snap).count(parse_query(qs[i], snap->cfg))) want.push_back(std::to_string(i));
    CHECK(got == want);
  }
  CHECK(cand < total);
  std::printf("       %.0f%% of stored queries run per document\n", 100.0 * double(cand) / double(total));
}
