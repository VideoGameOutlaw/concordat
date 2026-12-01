#include <algorithm>

#include "check.hpp"
#include "core/rng.hpp"
#include "text/analyzer.hpp"
#include "text/stem.hpp"
#include "text/unicode.hpp"

using namespace cc;

TEST(utf8_validation) {
  auto bad = [](std::string s, size_t at) { CHECK_MSG(utf8_error(s) == at, s); };
  CHECK(utf8_error("plain \xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80") == std::string::npos);
  bad("a\xc0\xaf", 1);          // overlong
  bad("\xe0\x80\xaf", 0);       // overlong
  bad("\xf0\x80\x80\x80", 0);   // overlong
  bad("ab\xed\xa0\x80", 2);     // surrogate
  bad("\xf4\x90\x80\x80", 0);   // above U+10FFFF
  bad("\xf5\x80\x80\x80", 0);
  bad("x\x80", 1);
  bad("\xe2\x82", 0);           // truncated
  bad("ok\xff", 2);
  // Every scalar value round-trips.
  for (char32_t c = 0; c < 0x110000; c += c < 0x3000 ? 1 : 37) {
    if (c >= 0xD800 && c < 0xE000) continue;
    std::string s;
    utf8_put(s, c);
    size_t i = 0;
    CHECK(utf8_error(s) == std::string::npos && utf8_next(s, i) == c && i == s.size());
  }
  // Decoding arbitrary bytes always terminates and agrees with validation.
  Rng r(1);
  for (int t = 0; t < 5000; t++) {
    std::string s;
    for (size_t n = r.below(12); n; n--) s += char(r.chance(0.5) ? r.below(256) : 0x80 + r.below(128));
    Cps c = utf8_decode(s);
    CHECK((utf8_error(s) == std::string::npos) == (utf8_encode(c) == s));
  }
}

TEST(normalisation_known) {
  CHECK(nfd(U"é") == U"é");
  CHECK(nfc(U"é") == U"é");
  CHECK(nfc(U"ḍ̇") == U"ḍ̇");       // canonical ordering
  CHECK(nfd(U"Ǖ") == U"Ǖ");
  CHECK(nfc(U"Å") == U"Å");                   // outside the subset: unchanged
  CHECK(nfd(U"각") == U"각");
  CHECK(nfc(U"각") == U"각");
  CHECK(compat(U"ﬁＡ") == U"fiA");
  CHECK(case_fold(U"Straße İ") == U"strasse i̇");
  CHECK(case_fold(U"ΣΑ") == U"σα");
  CHECK(strip_marks(U"éñḍ") == U"end");
  // NFC and NFD are idempotent and agree with each other on random strings from the subset.
  Rng r(2);
  for (int t = 0; t < 3000; t++) {
    Cps s;
    for (size_t n = r.below(8); n; n--) s += char32_t(r.chance(0.4) ? 0x300 + r.below(0x40) : r.chance(0.5) ? 0x41 + r.below(26) : 0xC0 + r.below(0x1C0));
    CHECK(nfd(nfc(s)) == nfd(s));
    CHECK(nfc(nfd(s)) == nfc(s));
    CHECK(nfc(nfc(s)) == nfc(s));
  }
}

TEST(segmentation) {
  auto words = [](std::string s) {
    std::string o;
    for (auto& w : segment_words(s)) o += (o.empty() ? "" : "|") + s.substr(w.begin, w.end - w.begin);
    return o;
  };
  CHECK(words("The keeper's 3.14 cards, isn't it?") == "The|keeper's|3.14|cards|isn't|it");
  CHECK(words("snake_case 1,000 end.") == "snake_case|1,000|end");
  CHECK(words("'quoted' rock-n-roll") == "quoted|rock|n|roll");
  CHECK(words("e\xcc\x81t\xc3\xa9") == "e\xcc\x81t\xc3\xa9");
  CHECK(words("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e \xe3\x82\xab\xe3\x83\xbc\xe3\x83\x89") == "\xe6\x97\xa5|\xe6\x9c\xac|\xe8\xaa\x9e|\xe3\x82\xab\xe3\x83\xbc\xe3\x83\x89");
  CHECK(words("") == "" && words(" .,- ") == "");
  CHECK(segment_words("year 1904")[1].numeric);
  auto t = Analyzer({AnalyzerConfig::PorterStem, true, true}).analyze("The Keepers were cataloguing the CARDS");
  CHECK(t.size() == 3 && t[0].term == "keeper" && t[0].pos == 1 && t[1].term == "catalogu" && t[2].term == "card" && t[2].pos == 5);
  CHECK(t[2].begin == 33 && t[2].end == 38);
  CHECK(Analyzer({AnalyzerConfig::None, false, false}).analyze("\xc3\x89t\xc3\xa9")[0].term == "ete");
}

TEST(stemmers_published_examples) {
  // Examples printed in Porter's 1980 paper, rule by rule, followed through the whole algorithm.
  const char* ex[][2] = {
      {"caresses", "caress"}, {"ponies", "poni"}, {"ties", "ti"}, {"caress", "caress"}, {"cats", "cat"}, {"feed", "feed"}, {"agreed", "agre"},
      {"plastered", "plaster"}, {"bled", "bled"}, {"motoring", "motor"}, {"sing", "sing"}, {"conflated", "conflat"}, {"troubled", "troubl"},
      {"sized", "size"}, {"hopping", "hop"}, {"tanned", "tan"}, {"falling", "fall"}, {"hissing", "hiss"}, {"fizzed", "fizz"}, {"failing", "fail"},
      {"filing", "file"}, {"happy", "happi"}, {"sky", "sky"}, {"relational", "relat"}, {"conditional", "condit"}, {"rational", "ration"},
      {"valenci", "valenc"}, {"hesitanci", "hesit"}, {"digitizer", "digit"}, {"conformabli", "conform"}, {"radicalli", "radic"},
      {"differentli", "differ"}, {"vileli", "vile"}, {"analogousli", "analog"}, {"vietnamization", "vietnam"}, {"predication", "predic"},
      {"operator", "oper"}, {"feudalism", "feudal"}, {"decisiveness", "decis"}, {"hopefulness", "hope"}, {"callousness", "callous"},
      {"formaliti", "formal"}, {"sensitiviti", "sensit"}, {"sensibiliti", "sensibl"}, {"triplicate", "triplic"}, {"formative", "form"},
      {"formalize", "formal"}, {"electriciti", "electr"}, {"electrical", "electr"}, {"hopeful", "hope"}, {"goodness", "good"}, {"revival", "reviv"},
      {"allowance", "allow"}, {"inference", "infer"}, {"airliner", "airlin"}, {"gyroscopic", "gyroscop"}, {"adjustable", "adjust"},
      {"defensible", "defens"}, {"irritant", "irrit"}, {"replacement", "replac"}, {"adjustment", "adjust"}, {"dependent", "depend"},
      {"adoption", "adopt"}, {"homologou", "homolog"}, {"communism", "commun"}, {"activate", "activ"}, {"angulariti", "angular"},
      {"homologous", "homolog"}, {"effective", "effect"}, {"bowdlerize", "bowdler"}, {"probate", "probat"}, {"rate", "rate"}, {"cease", "ceas"},
      {"controll", "control"}, {"roll", "roll"}, {"generalizations", "gener"}, {"oscillators", "oscil"}};
  for (auto& e : ex) CHECK_MSG(porter_stem(e[0]) == e[1], std::string(e[0]) + " -> " + porter_stem(e[0]));
  const char* s[][2] = {{"ladies", "lady"}, {"churches", "churche"}, {"shoes", "shoe"}, {"cats", "cat"}, {"corpus", "corpus"}, {"glass", "glass"}, {"dies", "dy"}};
  for (auto& e : s) CHECK_MSG(s_stem(e[0]) == e[1], std::string(e[0]) + " -> " + s_stem(e[0]));
}

TEST(phonetic_known_answers) {
  const char* s[][2] = {{"Robert", "R163"}, {"Rupert", "R163"}, {"Ashcraft", "A261"}, {"Ashcroft", "A261"}, {"Tymczak", "T522"}, {"Pfister", "P236"}, {"Honeyman", "H555"}, {"Lee", "L000"}};
  for (auto& e : s) CHECK_MSG(soundex(e[0]) == e[1], soundex(e[0]));
  const char* n[][2] = {{"macdonald", "MCDANALD"}, {"knuth", "NAT"}, {"phillips", "FALAP"}, {"brown", "BRAN"}, {"browne", "BRAN"}, {"schmidt", "SNAD"}};
  for (auto& e : n) CHECK_MSG(nysiis(e[0]) == e[1], std::string(e[0]) + " -> " + nysiis(e[0]));
  CHECK(nysiis("catherine") == nysiis("katharyn") || nysiis("katherine") == nysiis("catherine"));
}

TEST(language_identification) {
  const char* s[][2] = {
      {"en", "where would you like to keep the old letters that nobody reads"},
      {"de", "ich habe den alten Brief nicht gelesen und werde ihn morgen suchen"},
      {"fr", "je ne sais pas pourquoi les vieilles lettres sont dans cette maison"},
      {"es", "no hay nadie que quiera leer las cartas viejas de la casa"},
      {"it", "non so perché le vecchie lettere sono ancora nella casa del nonno"},
      {"nl", "ik weet niet waarom de oude brieven nog altijd in het huis liggen"}};
  for (auto& e : s) {
    auto g = identify_language(e[1]);
    CHECK_MSG(g[0].lang == e[0] && g[0].posterior > 0.9, std::string(e[0]) + " guessed " + g[0].lang);
    double z = 0;
    for (auto& x : g) z += x.posterior;
    CHECK_NEAR(z, 1, 1e-12);
  }
}

TEST(grams_synonyms_compounds) {
  CHECK((char_ngrams("caf\xc3\xa9", 3) == std::vector<std::string>{"caf", "af\xc3\xa9"}));
  CHECK((word_ngrams({"a", "b", "c"}, 2) == std::vector<std::string>{"a b", "b c"}));
  Synonyms s;
  s.add_group({"book", "volume"});
  s.add_group({"volume", "tome"});
  CHECK((s.expand("tome") == std::vector<std::string>{"book", "tome", "volume"}));
  CHECK((s.expand("card") == std::vector<std::string>{"card"}));
  std::map<std::string, double> d{{"buch", 50}, {"binder", 20}, {"bibliothek", 40}, {"kunde", 10}, {"buchbinder", 3}, {"arbeit", 30}, {"zimmer", 25}};
  CHECK((split_compound("buchbinder", d) == std::vector<std::string>{"buch", "binder"}));
  CHECK((split_compound("bibliothekszimmer", d) == std::vector<std::string>{"bibliothek", "zimmer"}));
  CHECK((split_compound("unbekannt", d) == std::vector<std::string>{"unbekannt"}));
  d["buchbinder"] = 100000;
  CHECK((split_compound("buchbinder", d) == std::vector<std::string>{"buchbinder"}));
  // Against exhaustive enumeration of every split (without linking letters).
  Rng r(3);
  for (int t = 0; t < 300; t++) {
    std::map<std::string, double> dict;
    for (int k = 0; k < 8; k++) { std::string w; for (size_t n = 1 + r.below(3); n; n--) w += char('a' + r.below(2)); dict[w] = double(1 + r.below(20)); }
    std::string w;
    for (size_t n = 1 + r.below(7); n; n--) w += char('a' + r.below(2));
    double best = -1;
    for (uint32_t m = 0; m < 1u << (w.size() - 1); m++) {
      std::vector<std::string> p(1);
      for (size_t i = 0; i < w.size(); i++) { p.back() += w[i]; if (i + 1 < w.size() && m >> i & 1) p.emplace_back(); }
      double s2 = 0;
      for (auto& x : p) s2 += dict.count(x) ? std::log(dict[x]) : -1e9;
      if (s2 > -1e8) best = std::max(best, s2 / double(p.size()));
    }
    auto got = split_compound(w, dict, 1);
    double s3 = 0;
    for (auto& x : got) s3 += dict.count(x) ? std::log(dict[x]) : -1e9;
    if (best >= 0) CHECK_NEAR(s3 / double(got.size()), best, 1e-9);
    else CHECK(got.size() == 1 && got[0] == w);
  }
}
