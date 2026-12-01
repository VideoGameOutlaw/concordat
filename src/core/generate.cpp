#include "core/generate.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "core/rng.hpp"

namespace cc {

namespace {

struct Subject {
  const char* name;
  const char* words[14];
  double lat, lon;
};
const Subject kSubjects[] = {
    {"tides", {"tide", "harbour", "moon", "current", "estuary", "gauge", "ebb", "spring", "storm", "channel", "shoal", "level", "coast", "pilot"}, 51, -2},
    {"bees", {"hive", "swarm", "queen", "comb", "nectar", "forage", "keeper", "honey", "brood", "clover", "wax", "drone", "orchard", "season"}, 47, 8},
    {"bridges", {"arch", "span", "pier", "cable", "girder", "river", "load", "stone", "truss", "deck", "flood", "mason", "timber", "crossing"}, 43, 12},
    {"stars", {"comet", "orbit", "lens", "meridian", "eclipse", "catalogue", "planet", "observer", "parallax", "nebula", "dust", "spectrum", "night", "clock"}, 28, -16},
    {"bread", {"oven", "flour", "leaven", "crust", "mill", "grain", "baker", "salt", "rye", "dough", "loaf", "hearth", "harvest", "guild"}, 48, 2},
    {"maps", {"survey", "chart", "compass", "projection", "border", "scale", "atlas", "engraver", "route", "valley", "legend", "contour", "station", "chain"}, 52, 5},
    {"clocks", {"escapement", "pendulum", "spring", "gear", "tower", "hour", "maker", "balance", "dial", "weight", "chime", "bell", "longitude", "wheel"}, 46, 6},
    {"gardens", {"rose", "hedge", "seed", "orchard", "frost", "soil", "terrace", "glasshouse", "fountain", "walk", "herb", "bulb", "moss", "border"}, 35, 135},
    {"trains", {"engine", "signal", "platform", "gauge", "tunnel", "station", "timetable", "boiler", "carriage", "freight", "junction", "viaduct", "whistle", "conductor"}, 40, -75},
    {"music", {"organ", "chord", "fugue", "choir", "tuning", "string", "bell", "scale", "score", "pipe", "rhythm", "melody", "lute", "manuscript"}, 48, 16},
};
constexpr size_t kTopics = sizeof kSubjects / sizeof kSubjects[0];
const char* kCommon[] = {"the", "of", "and", "a", "in", "to", "with", "from", "for", "by", "on", "that", "was", "is", "at", "as", "were", "which", "under", "between"};
const char* kGeneral[] = {"history", "account", "method", "letter", "record", "study", "observation", "village", "winter", "summer", "early", "later", "measured", "described",
                          "compared", "repaired", "copied", "found", "kept", "lost", "public", "private", "northern", "southern", "old", "new", "great", "small", "patient",
                          "careful", "common", "rare", "paper", "copper", "iron", "glass", "silver", "water", "wind", "light", "shadow", "market", "school", "council",
                          "journey", "family", "workshop", "notebook", "drawing", "instrument", "question", "answer", "theory", "practice", "custom", "law"};
const char* kTitleNouns[] = {"History", "Account", "Method", "Letter", "Record", "Study", "Observation", "Journey", "Drawing", "Question", "Theory", "Notebook"};
const char* kAuthors[] = {"Orla Venn", "Tomas Reik", "Ines Caldera", "Piet Marlow", "Hana Sorel", "Bram Aldous", "Lucia Ferro", "Edda Lindqvist", "Marcus Thole", "Yuki Amano",
                          "Pilar Quint", "Jonas Wether", "Amara Osei", "Filip Dragan", "Nell Harrow", "Samir Haddad"};
const char* kShelves[] = {"reading room", "stacks", "annexe", "rare books", "map room"};
const char* kCopulas[] = {"measured", "described", "compared", "repaired", "copied", "found", "kept", "lost"};

// Invented words for the long tail: deterministic, pronounceable.
std::string invented(size_t i) {
  static const char* a[] = {"bra", "cor", "del", "fen", "gal", "hol", "kes", "lum", "mar", "nor", "pel", "quo", "ras", "sil", "tor", "ul", "ver", "wen", "yar", "zim"};
  static const char* b[] = {"a", "e", "i", "o", "u", "an", "en", "ir", "ol", "us"};
  static const char* c[] = {"d", "k", "l", "m", "n", "r", "s", "t", "x", "th"};
  std::string s = a[i % 20];
  s += b[i / 20 % 10];
  s += c[i / 200 % 10];
  if (i >= 2000) s += b[i / 2000 % 10];
  return s;
}

std::string cap(std::string s) {
  if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 32);
  return s;
}

}  // namespace

std::vector<Json> generate_library(const LibraryOptions& o) {
  Rng r(o.seed);
  Zipf topic_word(14, 0.8), general(sizeof kGeneral / sizeof *kGeneral, 0.7), common(20, 1.0), tail(20000, 1.05);
  std::vector<Json> out;
  size_t child = 0;
  for (size_t n = 0; n < o.docs; n++) {
    size_t t = size_t(r.below(kTopics)), t2 = r.chance(0.35) ? size_t(r.below(kTopics)) : t;
    const Subject &s = kSubjects[t], &s2 = kSubjects[t2];
    auto tw = [&] { return std::string((r.chance(0.75) ? s : s2).words[topic_word.draw(r)]); };
    auto gw = [&] { return std::string(kGeneral[general.draw(r)]); };
    auto other = [&](const std::string& w) { std::string x = tw(); while (x == w) x = tw(); return x; };
    std::string noun = kTitleNouns[r.below(12)], one = tw(), two = other(one), title;
    switch (r.below(5)) {
      case 0: title = "The " + cap(one) + " and the " + cap(two); break;
      case 1: title = (std::string("AEIOU").find(noun[0]) != std::string::npos ? "An " : "A ") + noun + " of the " + cap(one); break;
      case 2: title = cap(one) + " under the " + cap(two); break;
      case 3: title = "On the " + cap(gw()) + " " + cap(one); break;
      default: title = cap(one) + ", " + cap(two) + " and " + cap(other(two));
    }
    // Abstract: a first-order chain over word classes (determiner, adjective, noun, verb, preposition).
    std::string body;
    size_t len = std::max<size_t>(6, size_t(double(o.words) * (0.4 + 1.2 * r.unit())));
    int state = 0, since = 0;
    for (size_t k = 0; k < len; k++) {
      std::string w;
      if (state == 0) { w = kCommon[common.draw(r)]; state = r.chance(0.4) ? 1 : 2; }
      else if (state == 1) { w = gw(); state = 2; }
      else if (state == 2) { w = r.chance(0.12) ? invented(tail.draw(r)) : tw(); state = r.chance(0.55) ? 3 : 0; }
      else { w = r.chance(0.6) ? kCopulas[r.below(8)] : gw(); state = 0; }
      bool first = body.empty() || body.back() == '.';
      if (!body.empty()) body += ' ';
      body += first ? cap(w) : w;
      since++;
      if (since > 7 && r.chance(0.15) && k + 1 < len) { body += '.'; since = 0; state = 0; }
    }
    body += '.';
    char id[24];
    std::snprintf(id, sizeof id, "b%06zu", n);
    Json d = Json::object();
    d.set("id", id).set("title", title).set("body", body);
    Json tags = Json::array();
    tags.push(s.name);
    if (t2 != t) tags.push(s2.name);
    Json authors = Json::array();
    authors.push(kAuthors[r.below(16)]);
    if (r.chance(0.2)) authors.push(kAuthors[r.below(16)]);
    d.set("subject", tags).set("author", authors).set("shelf", Json::array().push(kShelves[r.below(5)]));
    d.set("year", double(1700 + int(300 * std::sqrt(r.unit())))).set("pages", double(20 + int(400 * r.unit() * r.unit())));
    d.set("added", double((10000 + int(r.below(9000))) * 86400.0)).set("rating", std::round(r.unit() * 50) / 10);
    Json g = Json::object();
    g.set("lat", std::round((s.lat + r.normal() * 3) * 1e4) / 1e4).set("lon", std::round(std::clamp(s.lon + r.normal() * 4, -179.0, 179.0) * 1e4) / 1e4);
    d.set("place", g);
    if (o.dim) {
      Json v = Json::array();
      for (size_t k = 0; k < o.dim; k++) {
        Rng c1(t * 131 + k + 7), c2(t2 * 131 + k + 7);
        v.push(std::round((0.7 * c1.normal() + 0.3 * c2.normal() + 0.35 * r.normal()) * 1e4) / 1e4);
      }
      d.set("vec", v);
    }
    out.push_back(std::move(d));
    if (o.notes)
      for (size_t k = r.below(3); k; k--) {
        Json c = Json::object();
        std::snprintf(id, sizeof id, "n%06zu", child++);
        std::string parent = out[out.size() - 1].get("parent") ? out[out.size() - 1].get("parent")->str : out[out.size() - 1].get("id")->str;
        c.set("id", id).set("parent", parent).set("note", "A " + gw() + " reader " + std::string(kCopulas[r.below(8)]) + " the " + tw() + " page").set("stars", double(1 + r.below(5)));
        out.push_back(std::move(c));
      }
  }
  return out;
}

std::vector<std::vector<uint32_t>> generate_links(size_t n, uint64_t seed) {
  Rng r(seed);
  std::vector<std::vector<uint32_t>> g(n);
  std::vector<uint32_t> ends;
  for (uint32_t i = 0; i < n; i++) {
    std::set<uint32_t> to;
    for (size_t k = r.below(6); k && i; k--) to.insert(r.chance(0.7) && !ends.empty() ? ends[size_t(r.below(ends.size()))] : uint32_t(r.below(i)));
    for (uint32_t j : to) { g[i].push_back(j); ends.push_back(j); }
  }
  return g;
}

std::vector<JudgedQuery> generate_judgements(const std::vector<Json>& lib, size_t n, uint64_t seed) {
  Rng r(seed);
  std::vector<JudgedQuery> out;
  for (size_t q = 0; q < n; q++) {
    const Subject& s = kSubjects[r.below(kTopics)];
    std::set<std::string> words;
    while (words.size() < 2 + q % 2) words.insert(s.words[r.below(14)]);
    JudgedQuery j;
    j.id = "q" + std::to_string(q + 1);
    for (auto& w : words) j.text += (j.text.empty() ? "" : " ") + w;
    for (auto& d : lib) {
      const Json *body = d.get("body"), *tags = d.get("subject");
      if (!body || !tags) continue;
      bool same = !tags->arr.empty() && tags->arr[0].str == s.name;
      size_t hits = 0;
      for (auto& w : words) hits += body->str.find(w) != std::string::npos;
      int g = same ? (hits == words.size() ? 3 : hits ? 2 : 0) : hits == words.size() ? 1 : 0;
      if (g) j.grades.push_back({d.get("id")->str, g});
    }
    out.push_back(std::move(j));
  }
  return out;
}

}  // namespace cc
