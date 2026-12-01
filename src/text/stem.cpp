#include "text/stem.hpp"

#include <algorithm>
#include <utility>

namespace cc {

namespace {

struct Porter {
  std::string w;
  bool cons(size_t i) const {
    char c = w[i];
    if (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u') return false;
    return c != 'y' || i == 0 || !cons(i - 1);
  }
  // Number of VC sequences in the first n letters.
  int measure(size_t n) const {
    int m = 0;
    for (size_t i = 1; i < n; i++) m += cons(i) && !cons(i - 1);
    return m;
  }
  bool vowel(size_t n) const {
    for (size_t i = 0; i < n; i++) if (!cons(i)) return true;
    return false;
  }
  bool twin(size_t n) const { return n > 1 && w[n - 1] == w[n - 2] && cons(n - 1); }
  bool cvc(size_t n) const {
    if (n < 3 || !cons(n - 1) || cons(n - 2) || !cons(n - 3)) return false;
    char c = w[n - 1];
    return c != 'w' && c != 'x' && c != 'y';
  }
  bool ends(std::string_view s) const { return w.size() >= s.size() && std::string_view(w).substr(w.size() - s.size()) == s; }
  void swap_end(std::string_view s, std::string_view r) { w.replace(w.size() - s.size(), s.size(), r); }
  void table(std::initializer_list<std::pair<const char*, const char*>> rules, int min) {
    for (auto& [s, r] : rules) {
      if (!ends(s)) continue;
      if (measure(w.size() - std::string_view(s).size()) > min) swap_end(s, r);
      return;
    }
  }
  void run() {
    if (ends("sses")) swap_end("sses", "ss");
    else if (ends("ies")) swap_end("ies", "i");
    else if (!ends("ss") && ends("s")) swap_end("s", "");
    bool tail = false;
    if (ends("eed")) {
      if (measure(w.size() - 3) > 0) swap_end("eed", "ee");
    } else if (ends("ed") && vowel(w.size() - 2)) {
      swap_end("ed", "");
      tail = true;
    } else if (ends("ing") && vowel(w.size() - 3)) {
      swap_end("ing", "");
      tail = true;
    }
    if (tail) {
      if (ends("at") || ends("bl") || ends("iz")) w += 'e';
      else if (twin(w.size()) && w.back() != 'l' && w.back() != 's' && w.back() != 'z') w.pop_back();
      else if (measure(w.size()) == 1 && cvc(w.size())) w += 'e';
    }
    if (ends("y") && vowel(w.size() - 1)) w.back() = 'i';
    table({{"ational", "ate"}, {"tional", "tion"}, {"enci", "ence"}, {"anci", "ance"}, {"izer", "ize"}, {"abli", "able"},
           {"alli", "al"}, {"entli", "ent"}, {"eli", "e"}, {"ousli", "ous"}, {"ization", "ize"}, {"ation", "ate"},
           {"ator", "ate"}, {"alism", "al"}, {"iveness", "ive"}, {"fulness", "ful"}, {"ousness", "ous"},
           {"aliti", "al"}, {"iviti", "ive"}, {"biliti", "ble"}}, 0);
    table({{"icate", "ic"}, {"ative", ""}, {"alize", "al"}, {"iciti", "ic"}, {"ical", "ic"}, {"ful", ""}, {"ness", ""}}, 0);
    for (const char* s : {"al", "ance", "ence", "er", "ic", "able", "ible", "ant", "ement", "ment", "ent", "ion", "ou",
                          "ism", "ate", "iti", "ous", "ive", "ize"}) {
      if (!ends(s)) continue;
      size_t n = w.size() - std::string_view(s).size();
      bool ok = std::string_view(s) != "ion" || (n && (w[n - 1] == 's' || w[n - 1] == 't'));
      if (ok && measure(n) > 1) w.resize(n);
      break;
    }
    if (ends("e")) {
      size_t n = w.size() - 1;
      if (measure(n) > 1 || (measure(n) == 1 && !cvc(n))) w.pop_back();
    }
    if (measure(w.size()) > 1 && twin(w.size()) && w.back() == 'l') w.pop_back();
  }
};

bool plain(std::string_view w) {
  return std::all_of(w.begin(), w.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

std::string upper(std::string_view w) {
  std::string o;
  for (char c : w) {
    if (c >= 'a' && c <= 'z') o += char(c - 32);
    else if (c >= 'A' && c <= 'Z') o += c;
  }
  return o;
}

}  // namespace

std::string porter_stem(std::string_view w) {
  if (w.size() < 3 || !plain(w)) return std::string(w);
  Porter p{std::string(w)};
  p.run();
  return p.w;
}

std::string s_stem(std::string_view w) {
  std::string o(w);
  if (w.size() < 3 || !plain(w)) return o;
  auto ends = [&](std::string_view s) { return o.size() >= s.size() && std::string_view(o).substr(o.size() - s.size()) == s; };
  if (ends("ies") && !ends("eies") && !ends("aies")) o.replace(o.size() - 3, 3, "y");
  else if (ends("es") && !ends("aes") && !ends("ees") && !ends("oes")) o.pop_back();
  else if (ends("s") && !ends("us") && !ends("ss")) o.pop_back();
  return o;
}

std::string soundex(std::string_view in) {
  std::string w = upper(in);
  if (w.empty()) return w;
  auto code = [](char c) { return "01230120022455012623010202"[c - 'A']; };
  std::string o(1, w[0]);
  char last = code(w[0]);
  for (size_t i = 1; i < w.size() && o.size() < 4; i++) {
    char c = code(w[i]);
    if (w[i] == 'H' || w[i] == 'W') continue;
    if (c != '0' && c != last) o += c;
    last = c;
  }
  o.resize(4, '0');
  return o;
}

std::string nysiis(std::string_view in) {
  std::string w = upper(in);
  if (w.empty()) return w;
  auto head = [&](std::string_view a, std::string_view b) {
    if (w.compare(0, a.size(), a) == 0) { w.replace(0, a.size(), b); return true; }
    return false;
  };
  head("MAC", "MCC") || head("KN", "NN") || head("K", "C") || head("PH", "FF") || head("PF", "FF") || head("SCH", "SSS");
  for (auto [a, b] : {std::pair{"EE", "Y"}, {"IE", "Y"}, {"DT", "D"}, {"RT", "D"}, {"RD", "D"}, {"NT", "D"}, {"ND", "D"}})
    if (w.size() > 2 && w.compare(w.size() - 2, 2, a) == 0) { w.replace(w.size() - 2, 2, b); break; }
  auto vowel = [](char c) { return c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U'; };
  std::string key(1, w[0]);
  for (size_t i = 1; i < w.size(); i++) {
    if (w.compare(i, 2, "EV") == 0) w.replace(i, 2, "AF");
    else if (vowel(w[i])) w[i] = 'A';
    else if (w[i] == 'Q') w[i] = 'G';
    else if (w[i] == 'Z') w[i] = 'S';
    else if (w[i] == 'M') w[i] = 'N';
    else if (w.compare(i, 2, "KN") == 0) w.replace(i, 2, "NN");
    else if (w[i] == 'K') w[i] = 'C';
    else if (w.compare(i, 3, "SCH") == 0) w.replace(i, 3, "SSS");
    else if (w.compare(i, 2, "PH") == 0) w.replace(i, 2, "FF");
    else if (w[i] == 'H' && (!vowel(w[i - 1]) || i + 1 >= w.size() || !vowel(w[i + 1]))) w[i] = w[i - 1];
    else if (w[i] == 'W' && vowel(w[i - 1])) w[i] = w[i - 1];
    if (w[i] != key.back()) key += w[i];
  }
  if (key.size() > 1 && key.back() == 'S') key.pop_back();
  if (key.size() > 1 && key.compare(key.size() - 2, 2, "AY") == 0) key.replace(key.size() - 2, 2, "Y");
  if (key.size() > 1 && key.back() == 'A') key.pop_back();
  return key;
}

}  // namespace cc
