#include <cmath>
#include <cstdio>

#include "common.hpp"
#include "core/generate.hpp"
#include "query/assist.hpp"
#include "query/facets.hpp"
#include "rank/combine.hpp"
#include "rank/neardup.hpp"
#include "text/stem.hpp"

using namespace cc;

namespace {

const char* kUsage = R"(concordat - an information-retrieval engine

  concordat index DIR [FILE.jsonl|-]   add or replace documents (default: standard input), then commit
      --keyword a,b  fields kept as whole strings    --stem porter|s|none    --stop    --no-accents
      --trigrams     index for grep()                --fm  index for sub()   --flush-every N (default 5000)
  concordat delete DIR ID...           remove documents and commit
  concordat search DIR QUERY           ranked search; one JSON object per line, then a summary line
      --k N  --model M  --algo A  --field a,b  --and  --sort f:desc,..  --collapse F  --after SCORE,DOC
      --highlight F  --width N  --source  --synonyms FILE  --no-count  --batch FILE (one query per line; no QUERY)
      --rm3 FIELD    expand with feedback terms      --fuse M1,M2 reciprocal rank fusion of several models
      --hybrid QUERY reciprocal rank fusion with a second query, such as knn(...)
  concordat explain DIR QUERY ID       why a document scores what it does
  concordat parse DIR QUERY            the parsed and the optimised query
  concordat aggregate DIR SPEC         facets as JSON   --query Q
  concordat similar DIR ID FIELD       more like this   --k N
  concordat suggest DIR FIELD TEXT     completions      --k N  --correct   spelling correction instead
  concordat evaluate DIR JUDGED.jsonl  compare models: lines {"id","query","grades":{"doc":grade}}
      --models bm25,inl2,...  --k N  --rm3 FIELD  --learn (adds cross-validated LambdaMART over all models' scores)
  concordat topics DIR FIELD           LDA topics by Gibbs sampling   --topics N  --sweeps N  --words N
  concordat percolate DIR QUERIES.jsonl [DOCS.jsonl|-]   which stored queries {"name","query"} match each document
  concordat duplicates DIR FIELD       near-duplicate pairs   --threshold PERCENT (default 80)
  concordat generate                   a synthetic library as JSON lines
      --docs N  --seed N  --dim N  --words N  --notes  --judgements N  (judged queries instead of documents)
  concordat stats DIR | merge DIR | check DIR
  concordat analyze TEXT               tokens, stems, phonetic keys, language
  concordat plan REGEX                 the trigram plan for a regular expression

  models: bm25 bm25+ bm25l tfidf dirichlet jm inl2 pl2      algorithms: exhaustive taat maxscore wand bmw
  Exit status: 0 success, 1 damage found by check, 2 error.
)";

SearchOptions search_options(const Args& a) {
  SearchOptions o;
  if (a.has("model")) {
    auto m = SimConfig::named(a.get("model"));
    if (!m) throw UsageError("unknown model " + a.get("model"));
    o.sim = *m;
  }
  if (a.has("algo")) {
    auto g = algo_named(a.get("algo"));
    if (!g) throw UsageError("unknown algorithm " + a.get("algo"));
    o.algo = *g;
  }
  return o;
}

ParseOptions parse_options(const Args& a, Synonyms& syn) {
  ParseOptions p;
  p.default_fields = a.list("field");
  p.default_and = a.has("and");
  if (a.has("synonyms")) {  // one comma-separated group per line, already stemmed the way the index is
    each_line(a.get("synonyms"), [&](const std::string& l) {
      std::vector<std::string> g;
      for (size_t i = 0; i <= l.size();) { size_t e = std::min(l.find(',', i), l.size()); g.push_back(l.substr(i, e - i)); i = e + 1; }
      syn.add_group(g);
    });
    p.synonyms = &syn;
  }
  return p;
}

uint32_t find_id(const Snapshot& s, const std::string& id) {
  for (auto& v : s.segs)
    if (auto p = v.seg->postings(0, id))
      for (uint32_t d = p->next(); d != kNoDoc; d = p->next()) if (v.live(d)) return v.base + d;
  throw IndexError("no document with id \"" + id + "\"");
}

std::vector<std::string> plain_terms(const Query& q, const std::string& field) {
  std::vector<std::string> o;
  if (q.kind == Query::Term && q.field == field) o.push_back(q.text);
  for (size_t i = 0; i < q.kids.size(); i++)
    if (q.kind != Query::Bool || q.occ[i] != Occur::Not) for (auto& t : plain_terms(*q.kids[i], field)) o.push_back(t);
  return o;
}

QPtr with_feedback(Searcher& s, const QPtr& q, const std::string& field) {
  auto terms = plain_terms(*q, field);
  auto top = s.search(q, 10);
  return terms.empty() || top.empty() ? q : rm3(s, terms, field, top, 20, 0.5);
}

int cmd_index(int argc, char** argv) {
  Args a(argc, argv, {"stop", "no-accents", "trigrams", "fm"}, {"keyword", "stem", "flush-every"});
  Config c;
  std::string st = a.get("stem", "porter");
  if (st != "porter" && st != "s" && st != "none") throw UsageError("--stem must be porter, s or none");
  c.analyzer.stem = st == "porter" ? AnalyzerConfig::PorterStem : st == "s" ? AnalyzerConfig::SStem : AnalyzerConfig::None;
  c.analyzer.stop = a.has("stop");
  c.analyzer.accents = !a.has("no-accents");
  c.trigrams = a.has("trigrams");
  c.fm = a.has("fm");
  c.keyword_fields = a.list("keyword");
  long every = a.number("flush-every", 5000, 1, 10000000);
  Index ix(std::make_shared<FsDirectory>(a.at(0, "index directory")), c);
  long n = 0;
  size_t docs = each_line(a.pos.size() > 1 ? a.pos[1] : "-", [&](const std::string& l) {
    ix.put(Json::parse(l));
    if (++n % every == 0) { ix.flush(); while (ix.merge_step()) {} }
  });
  ix.flush();
  while (ix.merge_step()) {}
  uint64_t g = ix.commit();
  std::cout << Json::object().set("indexed", docs).set("generation", double(g)).set("documents", ix.snapshot()->live_docs()).set("segments", ix.segments()).dump() << "\n";
  return 0;
}

int cmd_delete(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  open_snapshot(a.at(0, "index directory"));
  Index ix(existing(a.pos[0]));
  size_t n = 0;
  for (size_t i = 1; i < a.pos.size(); i++) n += ix.erase(a.pos[i]);
  ix.commit();
  std::cout << Json::object().set("deleted", n).dump() << "\n";
  return 0;
}

void run_query(const SnapshotPtr& snap, const Args& a, const SearchOptions& base, const ParseOptions& po, const std::string& text) {
  SearchOptions o = base;
  if (a.has("after")) {
    std::string s = a.get("after");
    size_t c = s.find(',');
    if (c == std::string::npos) throw UsageError("--after is SCORE,DOC");
    o.after = Hit{uint32_t(std::strtoul(s.c_str() + c + 1, nullptr, 10)), std::strtod(s.c_str(), nullptr)};
  }
  size_t k = size_t(a.number("k", 10, 1, 1000000));
  QPtr q = parse_query(text, snap->cfg, po);
  Searcher s(snap, o);
  if (a.has("rm3")) q = with_feedback(s, q, a.get("rm3"));
  SearchStats st;
  std::vector<Hit> hits;
  if (a.has("fuse") || a.has("hybrid")) {
    std::vector<std::vector<std::string>> runs;
    std::map<std::string, uint32_t> doc;
    auto add = [&](const QPtr& x, const SearchOptions& so) {
      runs.emplace_back();
      for (auto& h : Searcher(snap, so).search(x, std::max<size_t>(100, k))) { runs.back().push_back(snap->id(h.doc)); doc[runs.back().back()] = h.doc; }
    };
    auto models = a.list("fuse");
    for (auto& m : models) {
      auto sc = SimConfig::named(m);
      if (!sc) throw UsageError("unknown model " + m);
      SearchOptions so = o;
      so.sim = *sc;
      add(q, so);
    }
    if (models.empty()) add(q, o);
    if (a.has("hybrid")) add(parse_query(a.get("hybrid"), snap->cfg, po), o);
    for (auto& [id, sc] : reciprocal_rank_fusion(runs)) if (hits.size() < k) hits.push_back({doc[id], sc});
  } else if (a.has("sort")) {
    hits = sort_hits(*snap, s.all(q), parse_sort(a.get("sort")), k);
  } else if (a.has("collapse")) {
    auto all = s.all(q);
    std::sort(all.begin(), all.end(), better);
    hits = collapse_hits(*snap, all, a.get("collapse"), k);
  } else {
    hits = s.search(q, k, &st);
  }
  size_t rank = 1;
  for (auto& h : hits) {
    Json j = Json::object();
    std::string src = snap->source(h.doc);
    j.set("rank", rank++).set("id", snap->id(h.doc)).set("score", h.score).set("doc", double(h.doc));
    if (a.has("highlight")) {
      Json d = Json::parse(src);
      const Json* f = d.get(a.get("highlight"));
      if (f && f->kind == Json::Str) j.set("snippet", snippet(f->str, highlight(s, q, h.doc, a.get("highlight")), size_t(a.number("width", 160, 10, 100000))));
    }
    if (a.has("source")) j.set("source", Json::parse(src));
    std::cout << j.dump() << "\n";
  }
  Json sum = Json::object();
  sum.set("query", text).set("returned", hits.size());
  if (!a.has("no-count")) sum.set("total", s.count(q));
  if (st.blocks_total) sum.set("scored", st.scored).set("blocks_decoded", st.blocks_decoded).set("blocks_total", st.blocks_total);
  std::cout << sum.dump() << "\n";
}

int cmd_search(int argc, char** argv) {
  Args a(argc, argv, {"and", "source", "no-count"},
         {"k", "model", "algo", "field", "sort", "collapse", "after", "highlight", "width", "synonyms", "batch", "rm3", "fuse", "hybrid"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  Synonyms syn;
  auto po = parse_options(a, syn);
  auto so = search_options(a);
  if (a.has("batch")) each_line(a.get("batch"), [&](const std::string& l) { run_query(snap, a, so, po, l); });
  else run_query(snap, a, so, po, a.at(1, "query"));
  return 0;
}

int cmd_explain(int argc, char** argv) {
  Args a(argc, argv, {"and"}, {"model", "algo", "field", "synonyms"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  Synonyms syn;
  auto po = parse_options(a, syn);
  QPtr q = parse_query(a.at(1, "query"), snap->cfg, po);
  std::cout << Searcher(snap, search_options(a)).explain(q, find_id(*snap, a.at(2, "document id"))).dump() << "\n";
  return 0;
}

int cmd_parse(int argc, char** argv) {
  Args a(argc, argv, {"and"}, {"field", "synonyms"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  Synonyms syn;
  auto po = parse_options(a, syn);
  QPtr q = parse_query(a.at(1, "query"), snap->cfg, po);
  std::cout << Json::object().set("parsed", to_string(*q)).set("optimised", to_string(*optimize(q))).dump() << "\n";
  return 0;
}

int cmd_aggregate(int argc, char** argv) {
  Args a(argc, argv, {"and"}, {"query", "field"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  Synonyms syn;
  std::vector<uint32_t> docs;
  for (auto& h : Searcher(snap).all(parse_query(a.get("query", "*"), snap->cfg, parse_options(a, syn)))) docs.push_back(h.doc);
  std::cout << aggregate(*snap, docs, Json::parse(a.at(1, "aggregation"))).dump() << "\n";
  return 0;
}

int cmd_similar(int argc, char** argv) {
  Args a(argc, argv, {}, {"k"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  Searcher s(snap);
  QPtr q = more_like_this(s, find_id(*snap, a.at(1, "document id")), a.at(2, "field"));
  for (auto& h : s.search(q, size_t(a.number("k", 10, 1, 10000)))) std::cout << Json::object().set("id", snap->id(h.doc)).set("score", h.score).dump() << "\n";
  std::cout << Json::object().set("query", to_string(*q)).dump() << "\n";
  return 0;
}

int cmd_suggest(int argc, char** argv) {
  Args a(argc, argv, {"correct"}, {"k"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  if (snap->cfg.field(a.at(1, "field")) < 0) throw IndexError("unknown field \"" + a.pos[1] + "\"");
  auto sg = Suggester::of_field(*snap, a.pos[1]);
  std::string text = Analyzer(snap->cfg.analyzer).normalize(a.at(2, "text"));
  size_t k = size_t(a.number("k", 10, 1, 10000));
  if (a.has("correct")) for (auto& [w, s] : sg.correct(text, k)) std::cout << Json::object().set("text", w).set("log_score", s).dump() << "\n";
  else for (auto& i : sg.complete(text, k)) std::cout << Json::object().set("text", i.text).set("weight", double(i.weight)).dump() << "\n";
  return 0;
}

int cmd_evaluate(int argc, char** argv) {
  Args a(argc, argv, {"learn"}, {"models", "k", "field", "rm3"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  size_t k = size_t(a.number("k", 10, 1, 1000));
  int mx = 1;
  auto js = read_judged(a.at(1, "judged queries"), mx);
  auto models = a.list("models");
  if (models.empty()) models = {"bm25", "tfidf", "dirichlet", "jm", "inl2"};
  Synonyms syn;
  auto po = parse_options(a, syn);
  std::vector<double> first;
  auto report = [&](const std::string& name, const std::vector<Run>& runs) {
    std::vector<double> nd;
    double ap = 0, rr = 0, p = 0, er = 0;
    for (size_t i = 0; i < js.size(); i++) {
      auto& g = js[i].grades;
      nd.push_back(ndcg(runs[i], g, k));
      ap += average_precision(runs[i], g);
      rr += reciprocal_rank(runs[i], g);
      p += precision_at(runs[i], g, k);
      er += err(runs[i], g, k, mx);
    }
    double n = std::max<double>(1, double(js.size())), mean = 0;
    for (double x : nd) mean += x / n;
    Json out = Json::object();
    out.set("model", name).set("queries", js.size()).set("ndcg", mean).set("map", ap / n).set("mrr", rr / n).set("precision", p / n).set("err", er / n);
    if (first.empty()) first = nd;
    else if (js.size() > 1) out.set("p_t", paired_t(nd, first).p).set("p_wilcoxon", wilcoxon(nd, first).p).set("p_randomization", randomization(nd, first, 20000, 1).p);
    std::cout << out.dump() << "\n";
  };
  for (auto& name : models) {
    auto m = SimConfig::named(name);
    if (!m) throw UsageError("unknown model " + name);
    SearchOptions o;
    o.sim = *m;
    std::vector<Run> runs;
    for (auto& j : js) {
      Searcher s(snap, o);
      QPtr q = parse_query(j.text, snap->cfg, po);
      if (a.has("rm3")) q = with_feedback(s, q, a.get("rm3"));
      runs.emplace_back();
      for (auto& h : s.search(q, 1000)) runs.back().push_back(snap->id(h.doc));
    }
    report(name, runs);
  }
  if (a.has("learn")) report("lambdamart", learned_runs(snap, js, po));
  return 0;
}

int cmd_percolate(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  Percolator p(open_snapshot(a.at(0, "index directory"))->cfg);
  each_line(a.at(1, "stored queries"), [&](const std::string& l) {
    Json j = Json::parse(l);
    const Json *n = j.get("name"), *q = j.get("query");
    if (!n || !q || n->kind != Json::Str || q->kind != Json::Str) throw IndexError("needs \"name\" and \"query\"");
    p.add(n->str, q->str);
  });
  each_line(a.pos.size() > 2 ? a.pos[2] : "-", [&](const std::string& l) {
    Json d = Json::parse(l), m = Json::array();
    for (auto& s : p.match(d)) m.push(s);
    std::cout << Json::object().set("id", *d.get("id")).set("matches", m).dump() << "\n";
  });
  return 0;
}

int cmd_duplicates(int argc, char** argv) {
  Args a(argc, argv, {}, {"threshold"});
  auto snap = open_snapshot(a.at(0, "index directory"));
  double th = double(a.number("threshold", 80, 1, 100)) / 100;
  std::vector<std::set<uint64_t>> sh;
  std::vector<std::vector<uint64_t>> sig;
  std::vector<std::string> ids;
  for (uint32_t d = 0; d < snap->max_doc; d++) {
    auto [v, l] = snap->locate(d);
    if (!v->live(l)) continue;
    Json j = Json::parse(snap->source(d));
    const Json* f = j.get(a.at(1, "field"));
    if (!f || f->kind != Json::Str) continue;
    std::vector<std::string> w;
    for (auto& t : Analyzer(snap->cfg.analyzer).analyze(f->str)) w.push_back(t.term);
    sh.push_back(shingles(w, 3));
    sig.push_back(minhash(sh.back(), 96));
    ids.push_back(snap->id(d));
  }
  size_t n = 0;
  for (auto [x, y] : lsh_pairs(sig, 24)) {
    if (sh[x].empty() || sh[y].empty()) continue;
    double s = jaccard(sh[x], sh[y]);
    if (s < th) continue;
    std::cout << Json::object().set("a", ids[x]).set("b", ids[y]).set("similarity", s).dump() << "\n";
    n++;
  }
  std::cout << Json::object().set("pairs", n).dump() << "\n";
  return 0;
}

int cmd_generate(int argc, char** argv) {
  Args a(argc, argv, {"notes"}, {"docs", "seed", "dim", "words", "judgements"});
  LibraryOptions o;
  o.docs = size_t(a.number("docs", 1000, 0, 10000000));
  o.seed = uint64_t(a.number("seed", 1, 0, 1L << 40));
  o.dim = size_t(a.number("dim", 8, 0, 256));
  o.words = size_t(a.number("words", 40, 1, 10000));
  o.notes = a.has("notes");
  auto lib = generate_library(o);
  if (a.has("judgements")) {
    for (auto& j : generate_judgements(lib, size_t(a.number("judgements", 50, 1, 100000)), o.seed + 1)) {
      Json g = Json::object();
      for (auto& [d, x] : j.grades) g.set(d, x);
      std::cout << Json::object().set("id", j.id).set("query", j.text).set("grades", g).dump() << "\n";
    }
    return 0;
  }
  for (auto& d : lib) std::cout << d.dump() << "\n";
  return 0;
}

int cmd_stats(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  auto snap = open_snapshot(a.at(0, "index directory"));
  Json segs = Json::array(), fields = Json::array();
  std::map<std::string, size_t> kinds;
  size_t bytes = 0, src = 0;
  for (auto& v : snap->segs) {
    size_t dead = v.dead ? v.dead->cardinality() : 0;
    segs.push(Json::object().set("documents", double(v.seg->docs())).set("deleted", dead).set("bytes", v.seg->file().size()));
    bytes += v.seg->file().size();
    for (auto& [n, s] : v.seg->section_sizes()) kinds[n.substr(0, n.find_first_of("0123456789"))] += s;
    for (uint32_t d = 0; d < v.seg->docs(); d++) src += v.seg->source(d).size();
  }
  for (auto& f : snap->cfg.fields) fields.push(Json::object().set("name", f.name).set("type", type_name(f.type)));
  Json sec = Json::object();
  for (auto& [n, s] : kinds) sec.set(n, s);
  std::cout << Json::object().set("generation", double(snap->generation)).set("documents", snap->live_docs()).set("index_bytes", bytes).set("source_bytes", src)
                   .set("segments", segs).set("sections", sec).set("fields", fields).dump() << "\n";
  return 0;
}

int cmd_merge(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  open_snapshot(a.at(0, "index directory"));
  Index ix(existing(a.pos[0]));
  size_t before = ix.segments();
  ix.merge_all();
  ix.commit();
  std::cout << Json::object().set("segments_before", before).set("segments", ix.segments()).dump() << "\n";
  return 0;
}

int cmd_check(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  Json bad = Json::array();
  try {
    open_snapshot(a.at(0, "index directory"));
    Index ix(existing(a.pos[0]));
    for (auto& p : ix.check()) bad.push(p);
  } catch (const FormatError& e) {
    bad.push(e.what());
  }
  bool ok = bad.arr.empty();
  std::cout << Json::object().set("ok", ok).set("problems", bad).dump() << "\n";
  return ok ? 0 : 1;
}

int cmd_analyze(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  const std::string& text = a.at(0, "text");
  for (auto& t : Analyzer({AnalyzerConfig::None, false, true}).analyze(text))
    std::cout << Json::object().set("term", t.term).set("position", double(t.pos)).set("begin", double(t.begin)).set("end", double(t.end)).set("porter", porter_stem(t.term))
                     .set("s", s_stem(t.term)).set("soundex", soundex(t.term)).set("nysiis", nysiis(t.term)).dump() << "\n";
  auto g = identify_language(text);
  std::cout << Json::object().set("language", g[0].lang).set("posterior", g[0].posterior).dump() << "\n";
  return 0;
}

int cmd_plan(int argc, char** argv) {
  Args a(argc, argv, {}, {});
  RegexTree t = parse_regex(a.at(0, "regular expression"));
  std::cout << Json::object().set("plan", plan_trigrams(t).str()).dump() << "\n";
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::ios::sync_with_stdio(false);
  const std::map<std::string, int (*)(int, char**)> cmds{
      {"index", cmd_index}, {"delete", cmd_delete}, {"search", cmd_search}, {"explain", cmd_explain}, {"parse", cmd_parse}, {"aggregate", cmd_aggregate},
      {"similar", cmd_similar}, {"suggest", cmd_suggest}, {"evaluate", cmd_evaluate}, {"percolate", cmd_percolate}, {"duplicates", cmd_duplicates}, {"topics", cmd_topics},
      {"generate", cmd_generate}, {"stats", cmd_stats}, {"merge", cmd_merge}, {"check", cmd_check}, {"analyze", cmd_analyze}, {"plan", cmd_plan}};
  std::string c = argc > 1 ? argv[1] : "";
  if (c == "help" || c == "--help" || c == "-h") { std::cout << kUsage; return 0; }
  auto it = cmds.find(c);
  if (it == cmds.end()) {
    std::cerr << (c.empty() ? "" : "unknown command " + c + "\n\n") << kUsage;
    return 2;
  }
  try {
    return it->second(argc, argv);
  } catch (const QueryError& e) {
    std::cerr << "query error: " << e.pretty() << "\n";
  } catch (const RegexError& e) {
    std::cerr << "regular expression error at " << e.pos << ": " << e.what() << "\n";
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
  }
  return 2;
}
