#include <algorithm>
#include <atomic>
#include <set>
#include <thread>

#include "check.hpp"
#include "corpus.hpp"
#include "oracle.hpp"
#include "query/assist.hpp"

using namespace cc;

namespace {
std::string show(const std::vector<Hit>& h) {
  std::string o;
  for (size_t i = 0; i < std::min<size_t>(h.size(), 8); i++) o += " " + std::to_string(h[i].doc) + "=" + format_number(h[i].score);
  return o + " (" + std::to_string(h.size()) + ")";
}
void same_matches(const std::vector<Hit>& a, const std::vector<Hit>& b, const std::string& what) {
  bool ok = a.size() == b.size();
  for (size_t i = 0; ok && i < a.size(); i++) ok = a[i].doc == b[i].doc && std::fabs(a[i].score - b[i].score) <= 1e-9 * (1 + std::fabs(b[i].score));
  CHECK_MSG(ok, what + "\n    engine" + show(a) + "\n    oracle" + show(b));
}
}  // namespace

TEST(oracle_every_query_type) {
  std::atomic<long> queries = 0, nonempty = 0;
  std::atomic<int> next = 0;
  const int corpora = int(scaled(260));
  auto work = [&] {
    for (int corpus; (corpus = next++) < corpora;) {
      Rng r(1100 + uint64_t(corpus));
      CorpusOptions o;
      o.docs = 20 + r.below(110);
      o.vocab = 6 + int(r.below(40));
      o.trigrams = corpus % 3 == 1;
      o.fm = corpus % 3 == 2;
      o.erase = r.below(20);
      o.flush_every = 5 + r.below(60);
      auto ix = random_index(r, o);
      auto snap = ix->snapshot();
      CHECK(ix->check().empty());
      SearchOptions so;
      so.sim = *SimConfig::named(kModelNames[corpus % 8]);
      Oracle oracle(*snap, so.sim);
      for (int k = 0; k < 800; k++) {
        std::string text = random_query(r, o.vocab, int(r.below(4)));
        QPtr q;
        try { q = parse_query(text, snap->cfg); } catch (const QueryError& e) { CHECK_MSG(false, e.pretty()); continue; }
        so.optimize = r.chance(0.7);
        auto got = Searcher(snap, so).all(q);
        same_matches(got, oracle.all(q), text + "  " + to_string(*q));
        queries++;
        nonempty += !got.empty();
        // Ranked search agrees with sorting everything, bit for bit.
        size_t topk = 1 + r.below(12);
        auto want = got;
        std::sort(want.begin(), want.end(), better);
        if (want.size() > topk) want.resize(topk);
        so.algo = Algo(r.below(5));
        auto ranked = Searcher(snap, so).search(q, topk);
        CHECK_MSG(ranked == want, text + " algo " + std::to_string(int(so.algo)) + "\n    got " + show(ranked) + "\n    want" + show(want));
        if (k % 16 == 0 && !got.empty()) {
          auto& h = got[r.below(got.size())];
          Json e = Searcher(snap, so).explain(q, h.doc);
          CHECK(e.get("match")->b && e.get("score")->num == h.score);
          CHECK(Searcher(snap, so).count(q) == got.size());
        }
      }
    }
  };
  std::vector<std::thread> pool;
  for (int t = 0; t < 4; t++) pool.emplace_back(work);
  for (auto& t : pool) t.join();
  std::printf("       %ld queries, %.0f%% with matches\n", queries.load(), 100.0 * double(nonempty) / double(queries));
}

// Larger corpora, so lists span many blocks and skipping really happens.
TEST(rank_safe_top_k_exact) {
  Rng r(12);
  long n = 0, scored[5] = {};
  for (int corpus = 0; corpus < int(scaled(8)); corpus++) {
    CorpusOptions o;
    o.docs = 3000 + r.below(3000);
    o.vocab = 40 + int(r.below(200));
    o.flush_every = corpus % 2 ? 900 : 0;
    o.children = false;
    o.max_len = 12;
    o.erase = corpus % 3 * 100;
    auto ix = random_index(r, o);
    auto snap = ix->snapshot();
    for (int k = 0; k < 350; k++) {
      std::string text;
      size_t terms = 1 + r.below(6);
      bool conj = r.chance(0.25);
      for (size_t t = 0; t < terms; t++) text += (t ? conj ? " AND " : " " : "") + (r.chance(0.8) ? "body:" + random_word(r, o.vocab) : "title:" + random_word(r, o.vocab));
      if (r.chance(0.2)) text += " -body:" + random_word(r, o.vocab);
      if (r.chance(0.15)) text = "body:\"" + random_word(r, o.vocab) + " " + random_word(r, o.vocab) + "\" " + text;
      if (r.chance(0.1)) text = "gauss(" + text + ", num, 10, 20)";
      if (r.chance(0.1)) text += " body:\"" + random_word(r, o.vocab) + " " + random_word(r, o.vocab) + "\"~2^1.5";
      QPtr q = parse_query(text, snap->cfg);
      SearchOptions so;
      so.sim = *SimConfig::named(kModelNames[r.below(8)]);
      size_t topk = r.chance(0.3) ? 1 : 1 + r.below(50);
      std::vector<Hit> base;
      for (int a = 0; a < 5; a++) {
        so.algo = Algo(a);
        SearchStats st;
        auto h = Searcher(snap, so).search(q, topk, &st);
        if (a == 0) base = h;
        else CHECK_MSG(h == base, text + " " + kModelNames[so.sim.model] + " algo " + std::to_string(a) + "\n    got " + show(h) + "\n    want" + show(base));
        scored[a] += long(st.scored);
      }
      n++;
      if (k % 10 == 0) {  // cursors: paging gives the same list as one long page
        so.algo = Algo::BlockMaxWand;
        auto full = Searcher(snap, so).search(q, 30);
        std::vector<Hit> paged;
        std::optional<Hit> after;
        for (int p = 0; p < 10; p++) {
          so.after = after;
          auto page = Searcher(snap, so).search(q, 3);
          paged.insert(paged.end(), page.begin(), page.end());
          if (page.size() < 3) break;
          after = page.back();
        }
        CHECK(paged == full);
      }
    }
  }
  std::printf("       %ld queries x 5 algorithms; documents scored relative to exhaustive: taat %.2f maxscore %.2f wand %.2f bmw %.2f\n", n,
              double(scored[1]) / double(scored[0]), double(scored[2]) / double(scored[0]), double(scored[3]) / double(scored[0]), double(scored[4]) / double(scored[0]));
  CHECK(scored[4] < scored[0] && scored[3] < scored[0] && scored[2] < scored[0]);
}

TEST(parser_meaning) {
  Config c;
  c.fields = {{"id", FieldType::Keyword, 0}, {"t", FieldType::Text, 0}, {"u", FieldType::Text, 0}, {"k", FieldType::Keyword, 0}, {"n", FieldType::Number, 0}, {"g", FieldType::Geo, 0}, {"v", FieldType::Vector, 2}};
  c.analyzer.stop = true;
  ParseOptions o;
  o.default_fields = {"t"};
  auto p = [&](const char* s) { return to_string(*parse_query(s, c, o)); };
  CHECK(p("cards") == "t:card");
  CHECK(p("a AND b OR c") == "(t:a t:c)" || p("x AND y OR z") == "((+t:x +t:y) t:z)");
  CHECK(p("x AND y OR z") == "((+t:x +t:y) t:z)");
  CHECK(p("x y") == "(t:x t:y)");
  CHECK(p("+x -y z") == "(+t:x -t:y t:z)");
  CHECK(p("NOT x") == "(+* -t:x)");
  CHECK(p("x AND NOT y") == "(+t:x -t:y)");
  CHECK(p("the x") == "t:x");
  CHECK(p("\"reading the card\"") == "t:\"read@0 card@2\"~0");
  CHECK(p("\"a\"") == "none" && p("the") == "none");
  CHECK(p("u:(x y)") == "(u:x u:y)");
  CHECK(p("k:Abc") == "k:Abc");
  CHECK(p("n:1900") == "n:[1900 TO 1900]" && p("n:>1900") == "n:{1900 TO null]" && p("n:[* TO 5}") == "n:[null TO 5}");
  CHECK(p("n:[1970-01-02 TO 1970-02]") == "n:[86400 TO 2678400]");
  CHECK(p("x^2.5") == "t:x^2.5" && p("(x y)^3") == "(t:x t:y)^3");
  CHECK(p("car*") == "t:car*" && p("c?r") == "t:wild(c?r)" && p("card~1") == "t:card~1" && p("card~") == "t:card~2");
  CHECK(p("a\\:b") == "t:b");
  CHECK(p("near(x, y, 3)") == "near(t:x, t:y)~3");
  CHECK(p("rock-climb") == "t:\"rock@0 climb@1\"~0");
  CHECK(p("_exists_:n") == "_exists_:n" && p("*") == "*" && p("n:*") == "_exists_:n");
  ParseOptions andy = o;
  andy.default_and = true;
  CHECK(to_string(*parse_query("x y", c, andy)) == "(+t:x +t:y)" && to_string(*parse_query("x OR y", c, andy)) == "(t:x t:y)");
  Synonyms syn;
  syn.add_group({"book", "volum"});
  o.synonyms = &syn;
  CHECK(p("volumes") == "(t:book t:volum)");
  o.default_fields.clear();
  CHECK(p("x") == "(t:x u:x)");
  CHECK(*parse_date("2000-02-29") == 951782400 && !parse_date("2001-02-29") && !parse_date("1999-13") && date_string(951782400) == "2000-02-29");
  for (double d = -40000; d < 40000; d += 13) CHECK(*parse_date(date_string(d * 86400)) == d * 86400);
}

TEST(parser_errors_are_precise) {
  Config c;
  c.fields = {{"id", FieldType::Keyword, 0}, {"t", FieldType::Text, 0}, {"n", FieldType::Number, 0}, {"g", FieldType::Geo, 0}, {"v", FieldType::Vector, 2}};
  struct E { const char* q; size_t pos; const char* has; };
  for (auto e : {E{"", 0, "query expected"}, E{"(a b", 4, "expected ')'"}, E{"a)", 1, "unmatched"}, E{"\"abc", 0, "unfinished quotation"}, E{"a AND", 5, "AND needs"},
                 E{"OR a", 0, "OR needs"}, E{"a OR", 4, "OR needs"}, E{"n:abc", 2, "not a number"}, E{"n:[1 5]", 5, "TO expected"}, E{"n:[1 TO 5", 9, "']' or '}'"},
                 E{"t:/a(/", 5, "regular expression"}, E{"x^y", 2, "number expected"}, E{"geo(t, 1, 2, 3)", 4, "is text, not geo"}, E{"geo(zz, 1, 2, 3)", 4, "unknown field"},
                 E{"knn(v, [1], 3)", 10, "vector has 1"}, E{"g:5", 2, "use geo()"}, E{"near(a b, 2)", 7, "expected ','"}, E{"a~9", 2, "whole number"}, E{"n:car*", 2, "does not apply"},
                 E{"x^-1", 2, "boost"}, E{"gauss(t:a, n, 1, 0)", 18, "scale"}, E{"a ]", 2, "unexpected ']'"}, E{"atleast(3, a, b)", 0, "fewer clauses"}}) {
    try {
      parse_query(e.q, c);
      CHECK_MSG(false, std::string("accepted ") + e.q);
    } catch (const QueryError& x) {
      CHECK_MSG(x.pos == e.pos && std::string(x.what()).find(e.has) != std::string::npos, std::string(e.q) + " -> " + x.what() + " at " + std::to_string(x.pos));
      CHECK(x.pretty().find('^') != std::string::npos);
    }
  }
}

TEST(parser_fuzz) {
  Rng r(13);
  CorpusOptions o;
  o.docs = 30;
  auto ix = random_index(r, o);
  auto snap = ix->snapshot();
  const char* bits[] = {"(", ")", "[", "]", "{", "}", "\"", "/", "~", "^", ":", " ", "*", "?", "\\", "+", "-", "!", "#", "AND", "OR", "NOT", " TO ", ",", "body:", "num:", "loc:", "near(",
                        "geo(", "knn(", "haschild(", "const(", "dismax(", "ab", "c", "1", "2.5", "\xc3\xa9", "\xff", "<", ">=", "_exists_:", "sub(\"", "grep(/", "atleast(2,"};
  long ok = 0;
  for (long t = 0; t < scaled(60000); t++) {
    std::string q;
    if (r.chance(0.5)) for (size_t n = r.below(14); n; n--) q += bits[r.below(sizeof bits / sizeof *bits)];
    else {
      q = random_query(r, 20, int(r.below(3)));
      for (size_t e = 1 + r.below(3); e && !q.empty(); e--) {
        size_t at = r.below(q.size());
        if (r.chance(0.4)) q.erase(at, 1 + r.below(3));
        else q.insert(at, bits[r.below(sizeof bits / sizeof *bits)]);
      }
    }
    try {
      QPtr p = parse_query(q, snap->cfg);
      if (t % 4 == 0) Searcher(snap).search(p, 5);
      ok++;
      checks_run++;
    } catch (const QueryError& e) {
      CHECK(e.pos <= q.size());
    } catch (const RegexError&) {
      checks_run++;  // automaton size limit met while running
    }
  }
  CHECK(ok > scaled(60000) / 60);
  std::string deep(5000, '(');
  CHECK_THROWS(parse_query(deep, snap->cfg), QueryError);
  std::string nots;
  for (int i = 0; i < 5000; i++) nots += "NOT ";
  CHECK_THROWS(parse_query(nots + "a", snap->cfg), QueryError);
}
