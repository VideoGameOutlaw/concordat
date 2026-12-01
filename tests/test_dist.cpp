#include <algorithm>

#include "check.hpp"
#include "corpus.hpp"
#include "dist/cluster.hpp"
#include "oracle.hpp"

using namespace cc;

namespace {
Config fields() {
  Config cfg;
  cfg.analyzer.stem = AnalyzerConfig::None;
  cfg.fields = {{"id", FieldType::Keyword, 0}, {"body", FieldType::Text, 0}, {"title", FieldType::Text, 0}, {"tag", FieldType::Keyword, 0},
                {"num", FieldType::Number, 0}, {"loc", FieldType::Geo, 0}, {"vec", FieldType::Vector, 3}, {"parent", FieldType::Keyword, 0}};
  return cfg;
}
}  // namespace

// With global statistics, any number of shards gives exactly the single index's answer: documents, scores and ties.
TEST(sharded_equals_single) {
  Rng r(51);
  for (int t = 0; t < int(scaled(12)); t++) {
    size_t shards = 1 + r.below(6);
    Cluster c(shards, 2, fields(), MergePolicy{2, 8});
    Index one(std::make_shared<SimDirectory>(), fields());
    size_t n = 60 + r.below(150);
    for (size_t k = 0; k < n; k++) {
      Json d = random_doc(r, k, 20, k && r.chance(0.2) ? "d" + std::to_string(r.below(k)) : "");
      c.put(d);
      one.put(d);
      if (k % 25 == 0) c.refresh();
      if (k % 40 == 0) one.flush();
    }
    c.refresh();
    c.merge();
    c.refresh();
    one.flush();
    auto snap = one.snapshot();
    auto view = c.view();
    auto compare = [&](const Cluster& cl, const Cluster::View& v) {
      for (int k = 0; k < 40; k++) {
        std::string text = random_query(r, 20, int(r.below(3)));
        QPtr q = parse_query(text, snap->cfg);
        SearchOptions so;
        so.algo = Algo(r.below(5));
        so.sim = *SimConfig::named(kModelNames[r.below(8)]);
        size_t topk = 1 + r.below(15);
        auto want = Searcher(snap, so).search(q, topk);
        auto got = cl.search(v, q, topk, so);
        bool ok = got.size() == want.size();
        for (size_t i = 0; ok && i < got.size(); i++) ok = got[i].id == snap->id(want[i].doc) && got[i].score == want[i].score;
        CHECK_MSG(ok, text + " over " + std::to_string(shards) + " shards");
        CHECK(cl.count(v, q) == Searcher(snap).count(q));
      }
    };
    compare(c, view);
    // Losing one replica of every shard changes nothing; a recovered one serves the same answers.
    for (size_t s = 0; s < shards; s++) c.fail(s, 0);
    c.refresh();
    compare(c, c.view());
    for (size_t s = 0; s < shards; s++) { c.recover(s, 0); c.fail(s, 1); }
    c.refresh();
    compare(c, c.view());
    CHECK_THROWS((c.fail(0, 0), c.refresh()), IndexError);
  }
}

TEST(consistent_view_and_reindex) {
  Rng r(52);
  for (int t = 0; t < int(scaled(10)); t++) {
    Cluster c(3, 1, fields());
    for (size_t k = 0; k < 80; k++) c.put(random_doc(r, k, 20, ""));
    c.refresh();
    auto old = c.view();
    QPtr all = parse_query("*", c.config());
    CHECK(c.count(old, all) == 80);
    for (size_t k = 0; k < 10; k++) c.put(random_doc(r, 200 + k, 20, ""));  // unrefreshed at the start of the copy
    Cluster::Reindex re(c, 1 + r.below(5), 1);
    size_t late = 0;
    while (re.step(7)) {
      if (late < 30) {
        if (r.chance(0.3)) { c.erase("d" + std::to_string(r.below(80))); }
        else c.put(random_doc(r, r.chance(0.5) ? r.below(80) : 300 + late, 20, ""));
        late++;
      }
    }
    c.refresh();
    re.target().refresh();
    CHECK(c.count(old, all) == 80);  // the old view still answers from its own moment
    // Same documents on both sides.
    auto ids = [&](const Cluster& x) {
      std::map<std::string, std::string> m;
      for (auto& s : x.view().shard)
        for (uint32_t d = 0; d < s->max_doc; d++) { auto [v, l] = s->locate(d); if (v->live(l)) m[s->id(d)] = s->source(d); }
      return m;
    };
    CHECK(ids(c) == ids(re.target()));
  }
}
