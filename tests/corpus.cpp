#include "corpus.hpp"

using namespace cc;

std::string random_word(Rng& r, int vocab) {
  static const Zipf z(400, 1.0);
  size_t i = z.draw(r) % size_t(vocab);
  std::string s;
  for (size_t x = i + 3; x; x /= 3) s += char('a' + x % 3);
  if (i % 11 == 0) s += "\xc3\xa9";
  return s;
}

Json random_doc(Rng& r, size_t n, int vocab, const std::string& parent, size_t max_len) {
  Json d = Json::object();
  d.set("id", "d" + std::to_string(n));
  auto text = [&](size_t max) {
    std::string s;
    for (size_t k = 1 + r.below(max); k; k--) s += (s.empty() ? "" : r.chance(0.1) ? ". " : " ") + random_word(r, vocab);
    return s;
  };
  if (r.chance(0.95)) d.set("body", text(max_len));
  if (r.chance(0.7)) d.set("title", text(5));
  if (r.chance(0.8)) {
    Json t = Json::array();
    for (size_t k = 1 + r.below(3); k; k--) t.push(std::string(1, char('p' + r.below(5))));
    d.set("tag", t);
  }
  if (r.chance(0.8)) d.set("num", double(r.range(-20, 40)) / (r.chance(0.3) ? 4 : 1));
  if (r.chance(0.6)) { Json g = Json::object(); g.set("lat", r.unit() * 20 - 10).set("lon", r.unit() * 20 - 10); d.set("loc", g); }
  if (r.chance(0.6)) { Json v = Json::array(); for (int k = 0; k < 3; k++) v.push(double(r.range(-4, 4))); d.set("vec", v); }
  if (!parent.empty()) d.set("parent", parent);
  return d;
}

std::unique_ptr<Index> random_index(Rng& r, const CorpusOptions& o, std::shared_ptr<Directory> dir) {
  Config cfg;
  cfg.trigrams = o.trigrams;
  cfg.fm = o.fm;
  cfg.analyzer.stem = AnalyzerConfig::None;
  // Every field is known from the start, so a query never meets an unknown field.
  cfg.fields = {{"id", FieldType::Keyword, 0}, {"body", FieldType::Text, 0}, {"title", FieldType::Text, 0}, {"tag", FieldType::Keyword, 0},
                {"num", FieldType::Number, 0}, {"loc", FieldType::Geo, 0}, {"vec", FieldType::Vector, 3}, {"parent", FieldType::Keyword, 0}};
  if (!dir) dir = std::make_shared<SimDirectory>();
  auto ix = std::make_unique<Index>(dir, cfg);
  for (size_t n = 0; n < o.docs; n++) {
    std::string parent = o.children && n && r.chance(0.3) ? "d" + std::to_string(r.below(n)) : "";
    size_t id = r.chance(0.05) && n ? r.below(n) : n;  // sometimes an update
    ix->put(random_doc(r, id, o.vocab, parent, o.max_len));
    if (o.flush_every && n % o.flush_every == o.flush_every - 1) ix->flush();
  }
  ix->flush();
  for (size_t e = 0; e < o.erase; e++) ix->erase("d" + std::to_string(r.below(o.docs)));
  ix->flush();
  for (size_t m = 0; m < o.merges; m++) ix->merge_step();
  return ix;
}

std::string random_query(Rng& r, int vocab, int depth) {
  auto w = [&] { return random_word(r, vocab); };
  auto fw = [&] { return (r.chance(0.6) ? "body:" : r.chance(0.5) ? "title:" : "") + w(); };
  std::string q;
  auto sub = [&] { return random_query(r, vocab, depth - 1); };
  std::function<std::string(int)> span = [&](int d) -> std::string {
    if (d <= 0 || r.chance(0.4)) return w();
    switch (r.below(5)) {
      case 0: return "onear(" + span(d - 1) + ", " + span(d - 1) + ", " + std::to_string(r.below(5)) + ")";
      case 1: return "near(" + span(d - 1) + ", " + span(d - 1) + (r.chance(0.3) ? ", " + w() : "") + ", " + std::to_string(r.below(5)) + ")";
      case 2: return "first(" + span(d - 1) + ", " + std::to_string(1 + r.below(8)) + ")";
      case 3: return "snot(" + span(d - 1) + ", " + span(d - 1) + ")";
      default: return "sor(" + span(d - 1) + ", " + span(d - 1) + ")";
    }
  };
  switch (depth <= 0 ? r.below(14) : r.below(24)) {
    case 0: case 1: case 2: q = fw(); break;
    case 3: {
      q = "body:\"" + w();
      for (size_t k = 1 + r.below(2); k; k--) q += " " + w();
      q += "\"";
      if (r.chance(0.5)) q += "~" + std::to_string(r.below(6));
      break;
    }
    case 4: q = "body:" + w().substr(0, 1 + r.below(2)) + "*"; break;
    case 5: q = r.chance(0.5) ? "body:" + w().substr(0, 1) + "?" + (r.chance(0.5) ? "*a" : "c") : "tag:[p TO r}"; break;
    case 6: q = "body:" + w() + "~" + std::to_string(r.below(3)); break;
    case 7: q = std::string("body:/") + (r.chance(0.5) ? "a[bc]+" : r.chance(0.5) ? "(ab|c).?" : ".*b.c") + "/"; break;
    case 8: q = "num:" + std::string(r.chance(0.5) ? "[" : "{") + std::to_string(r.range(-25, 20)) + " TO " + (r.chance(0.2) ? "*" : std::to_string(r.range(0, 45))) + (r.chance(0.5) ? "]" : "}"); break;
    case 9: q = "tag:" + std::string(1, char('p' + r.below(6))); break;
    case 10: q = r.chance(0.5) ? "geo(loc, " + std::to_string(r.range(-10, 10)) + ", " + std::to_string(r.range(-10, 10)) + ", " + std::to_string(r.below(1500)) + ")" : "box(loc, -5, -6, " + std::to_string(r.range(-5, 9)) + ", " + std::to_string(r.range(-6, 9)) + ")"; break;
    case 11: q = r.chance(0.5) ? "_exists_:" + std::string(r.chance(0.5) ? "title" : "num") : r.chance(0.5) ? "num:>=" + std::to_string(r.range(-5, 30)) : "body:[ab TO cc]"; break;
    case 12: { q = span(2); if (q.find('(') == std::string::npos) q = "first(" + q + ", 3)"; q = "body:" + q; break; }
    case 13: q = r.chance(0.4) ? "knn(vec, [" + std::to_string(r.range(-4, 4)) + ",1,0], " + std::to_string(1 + r.below(12)) + ")" : r.chance(0.5) ? "body:sub(\"" + w().substr(0, 2) + " " + w().substr(0, 1) + "\")" : "body:grep(/" + w() + " [ab]+c/)"; break;
    case 14: q = sub() + " " + sub(); break;
    case 15: q = sub() + " OR " + sub() + " OR " + sub(); break;
    case 16: q = sub() + " AND " + sub(); break;
    case 17: q = sub() + " AND NOT " + sub(); break;
    case 18: q = "+" + sub() + " " + sub() + " -" + sub(); break;
    case 19: q = "#" + sub() + " " + sub() + " " + sub(); break;
    case 20: q = "dismax(" + sub() + ", " + sub() + ", 0.3)"; break;
    case 21: q = r.chance(0.5) ? "const(" + sub() + ", 2.5)" : r.chance(0.5) ? "log1p(" + sub() + ", num)" : "gauss(" + sub() + ", num, 10, 8)"; break;
    case 22: q = r.chance(0.5) ? "haschild(" + sub() + ")" : "hasparent(" + sub() + ")"; break;
    default: q = "atleast(2, " + sub() + ", " + sub() + ", " + sub() + ")"; break;
  }
  if (depth > 0 || r.chance(0.3)) q = "(" + q + ")";
  if (r.chance(0.15)) q += "^" + std::string(r.chance(0.5) ? "2" : "0.3");
  return q;
}
