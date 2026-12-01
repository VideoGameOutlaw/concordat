#include "common.hpp"
#include "core/rng.hpp"
#include "query/search.hpp"
#include "rank/learn.hpp"
#include "rank/topics.hpp"

using namespace cc;

std::vector<Judged> read_judged(const std::string& file, int& mx) {
  std::vector<Judged> js;
  each_line(file, [&](const std::string& l) {
    Json j = Json::parse(l);
    const Json *q = j.get("query"), *g = j.get("grades");
    if (!q || q->kind != Json::Str || !g || g->kind != Json::Obj) throw IndexError("needs \"query\" and \"grades\"");
    Judged x{q->str, {}};
    for (auto& [d, v] : g->obj) {
      if (v.kind != Json::Num || v.num < 0 || v.num > 10 || v.num != double(int(v.num))) throw IndexError("grades are whole numbers from 0 to 10");
      x.grades[d] = int(v.num);
      mx = std::max(mx, int(v.num));
    }
    js.push_back(std::move(x));
  });
  return js;
}

std::vector<Run> learned_runs(const SnapshotPtr& snap, const std::vector<Judged>& js, const ParseOptions& po) {
  // Candidates: the top 100 of every model. Features: each model's score, 0 when the document was not retrieved.
  struct Item { RankQuery q; std::vector<uint32_t> docs; };
  std::vector<Item> items;
  for (auto& j : js) {
    QPtr q = parse_query(j.text, snap->cfg, po);
    std::map<uint32_t, std::vector<double>> rows;
    for (int m = 0; m < 8; m++) {
      SearchOptions o;
      o.sim = *SimConfig::named(kModelNames[m]);
      for (auto& h : Searcher(snap, o).search(q, 100)) {
        auto& r = rows[h.doc];
        r.resize(8, 0);
        r[size_t(m)] = h.score;
      }
    }
    Item it;
    for (auto& [d, r] : rows) {
      auto g = j.grades.find(snap->id(d));
      it.q.x.push_back(r);
      it.q.grade.push_back(g == j.grades.end() ? 0 : g->second);
      it.docs.push_back(d);
    }
    items.push_back(std::move(it));
  }
  std::vector<Run> runs(js.size());
  for (size_t fold = 0; fold < 2; fold++) {
    RankData train;
    for (size_t i = 0; i < items.size(); i++) if (i % 2 != fold && !items[i].docs.empty()) train.push_back(items[i].q);
    if (train.empty()) throw IndexError("--learn needs at least two judged queries with results");
    Lambdamart m;
    m.train(train);
    for (size_t i = fold; i < items.size(); i += 2) {
      std::vector<Hit> h;
      for (size_t k = 0; k < items[i].docs.size(); k++) h.push_back({items[i].docs[k], m.predict(items[i].q.x[k])});
      std::sort(h.begin(), h.end(), better);
      for (auto& x : h) runs[i].push_back(snap->id(x.doc));
      // Below the re-ranked candidates the BM25 order continues, so every list is as deep as the others.
      std::set<std::string> have(runs[i].begin(), runs[i].end());
      for (auto& x : Searcher(snap).search(parse_query(js[i].text, snap->cfg, po), 1000))
        if (std::string id = snap->id(x.doc); have.insert(id).second) runs[i].push_back(id);
    }
  }
  return runs;
}

int cmd_topics(int argc, char** argv) {
  Args a(argc, argv, {}, {"topics", "sweeps", "words", "seed"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  const std::string& field = a.at(1, "field");
  Docs docs;
  std::map<std::string, uint32_t> ids;
  std::vector<std::string> names;
  Analyzer an(snap->cfg.analyzer);
  for (uint32_t d = 0; d < snap->max_doc; d++) {
    auto [v, l] = snap->locate(d);
    if (!v->live(l)) continue;
    Json j = Json::parse(snap->source(d));
    const Json* f = j.get(field);
    if (!f || f->kind != Json::Str) continue;
    docs.emplace_back();
    for (auto& t : an.analyze(f->str)) {
      if (is_stop_word(t.term)) continue;
      auto [it, fresh] = ids.emplace(t.term, uint32_t(names.size()));
      if (fresh) names.push_back(t.term);
      docs.back().push_back(it->second);
    }
  }
  if (names.empty()) throw IndexError("no text in field \"" + field + "\"");
  size_t k = size_t(a.number("topics", 10, 1, 1000)), show = size_t(a.number("words", 8, 1, 1000));
  Lda m(docs, k, names.size(), 0.1, 0.01, uint64_t(a.number("seed", 1, 0, 1L << 40)));
  LdaRng r{uint64_t(a.number("seed", 1, 0, 1L << 40)) + 1};
  for (long s = a.number("sweeps", 200, 1, 100000); s; s--) m.sweep(docs, r);
  for (size_t t = 0; t < k; t++) {
    std::vector<std::pair<double, std::string>> w;
    for (size_t i = 0; i < names.size(); i++) w.push_back({-m.phi(t, i), names[i]});
    std::sort(w.begin(), w.end());
    Json words = Json::array();
    for (size_t i = 0; i < std::min(show, w.size()); i++) words.push(w[i].second);
    std::cout << Json::object().set("topic", t).set("tokens", m.topic_total[t]).set("words", words).dump() << "\n";
  }
  return 0;
}
