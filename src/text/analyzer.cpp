#include "text/analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "text/stem.hpp"
#include "text/unicode.hpp"

namespace cc {

bool is_stop_word(std::string_view w) {
  static const std::set<std::string, std::less<>> s{
      "a", "an", "and", "are", "as", "at", "be", "but", "by", "for", "from", "had", "has", "have", "he", "her", "his",
      "if", "in", "into", "is", "it", "its", "no", "not", "of", "on", "or", "she", "so", "such", "that", "the", "their",
      "then", "there", "these", "they", "this", "to", "was", "were", "which", "will", "with"};
  return s.count(w) > 0;
}

std::string Analyzer::normalize(std::string_view word) const {
  bool ascii = std::all_of(word.begin(), word.end(), [](char c) { return uint8_t(c) < 0x80; });
  if (ascii) {
    std::string o(word);
    for (char& c : o) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return o;
  }
  Cps c = nfc(case_fold(nfc(compat(utf8_decode(word)))));
  if (!cfg_.accents) c = nfc(strip_marks(c));
  std::string o;
  for (char32_t x : c) utf8_put(o, x == 0x2019 ? U'\'' : x);
  return o;
}

std::vector<Token> Analyzer::analyze(std::string_view text) const {
  std::vector<Token> out;
  uint32_t pos = 0;
  for (auto& w : segment_words(text)) {
    std::string t = normalize(text.substr(w.begin, w.end - w.begin));
    if (cfg_.stem != AnalyzerConfig::None && t.size() > 2 && t.compare(t.size() - 2, 2, "'s") == 0) t.resize(t.size() - 2);
    uint32_t p = pos++;
    if (cfg_.stop && is_stop_word(t)) continue;
    if (cfg_.stem == AnalyzerConfig::PorterStem) t = porter_stem(t);
    if (cfg_.stem == AnalyzerConfig::SStem) t = s_stem(t);
    if (t.size() > 255) t.resize(255);
    out.push_back({std::move(t), p, uint32_t(w.begin), uint32_t(w.end)});
  }
  return out;
}

std::vector<std::string> char_ngrams(std::string_view s, size_t n) {
  Cps c = utf8_decode(s);
  std::vector<std::string> o;
  for (size_t i = 0; n && i + n <= c.size(); i++) o.push_back(utf8_encode(c.substr(i, n)));
  return o;
}

std::vector<std::string> word_ngrams(const std::vector<std::string>& w, size_t n) {
  std::vector<std::string> o;
  for (size_t i = 0; n && i + n <= w.size(); i++) {
    std::string s = w[i];
    for (size_t k = 1; k < n; k++) s += ' ' + w[i + k];
    o.push_back(s);
  }
  return o;
}

void Synonyms::add_group(const std::vector<std::string>& g) {
  std::set<std::string> all(g.begin(), g.end());
  for (auto& t : g)
    if (auto it = m_.find(t); it != m_.end()) all.insert(it->second.begin(), it->second.end());
  for (auto& t : all) m_[t] = all;
}

std::vector<std::string> Synonyms::expand(const std::string& t) const {
  auto it = m_.find(t);
  if (it == m_.end()) return {t};
  return {it->second.begin(), it->second.end()};
}

std::vector<std::string> split_compound(const std::string& w, const std::map<std::string, double>& counts, size_t min_part) {
  // best[i][k]: highest sum of log counts covering the first i bytes with k parts.
  size_t n = w.size(), kmax = min_part ? n / min_part : n;
  struct Cell { double s = -1e300; size_t from = 0; std::string part; };
  std::vector<std::vector<Cell>> best(n + 1, std::vector<Cell>(kmax + 2));
  best[0][0].s = 0;
  for (size_t i = 0; i < n; i++)
    for (size_t k = 0; k <= kmax; k++) {
      if (best[i][k].s < -1e200) continue;
      for (size_t j = i + min_part; j <= n; j++) {
        std::string p = w.substr(i, j - i);
        auto it = counts.find(p);
        if (it == counts.end() || it->second <= 0) continue;
        double s = best[i][k].s + std::log(it->second);
        for (size_t link : {size_t(0), size_t(1), size_t(2)}) {
          size_t e = j + link;
          if (link && (e >= n || (link == 1 ? w[j] != 's' : w.compare(j, 2, "es") != 0))) continue;
          if (s > best[e][k + 1].s) best[e][k + 1] = {s, i, p};
        }
      }
    }
  double top = -1e300;
  size_t pick = 0;
  for (size_t k = 1; k <= kmax; k++)
    if (best[n][k].s > -1e200 && best[n][k].s / double(k) > top + 1e-12) { top = best[n][k].s / double(k); pick = k; }
  if (!pick) return {w};
  std::vector<std::string> o;
  for (size_t at = n, k = pick; k; k--) {
    o.push_back(best[at][k].part);
    at = best[at][k].from;
  }
  std::reverse(o.begin(), o.end());
  return o;
}

namespace {

struct Lang { const char* name; const char* text; };
// Written for this project; a few sentences each about the same plain things.
const Lang kLangs[] = {
    {"en", "The librarian keeps every card in a long wooden drawer, and the readers who come in the morning ask for the books "
           "that were written before the war. When the rain begins they stay near the window and talk about what they have "
           "found. Nobody knows which of the shelves will be opened next, but there is always something worth reading. "
           "She would have thought that this was the right way to keep things together with the other papers."},
    {"de", "Der Bibliothekar bewahrt jede Karte in einer langen Schublade aus Holz auf, und die Leser, die am Morgen kommen, "
           "fragen nach den Büchern, die vor dem Krieg geschrieben wurden. Wenn der Regen beginnt, bleiben sie am Fenster und "
           "sprechen über das, was sie gefunden haben. Niemand weiß, welches Regal als nächstes geöffnet wird, aber es gibt "
           "immer etwas zu lesen. Ich habe gedacht, dass man die Sachen nicht so leicht zusammen halten kann."},
    {"fr", "Le bibliothécaire garde chaque fiche dans un long tiroir en bois, et les lecteurs qui viennent le matin demandent "
           "les livres qui ont été écrits avant la guerre. Quand la pluie commence, ils restent près de la fenêtre et parlent "
           "de ce qu'ils ont trouvé. Personne ne sait quelle étagère sera ouverte ensuite, mais il y a toujours quelque chose "
           "à lire. Elle pensait que c'était la bonne façon de ranger les choses avec les autres papiers."},
    {"es", "El bibliotecario guarda cada ficha en un cajón largo de madera, y los lectores que vienen por la mañana piden los "
           "libros que se escribieron antes de la guerra. Cuando empieza la lluvia se quedan cerca de la ventana y hablan de "
           "lo que han encontrado. Nadie sabe qué estante se abrirá después, pero siempre hay algo que leer. Ella pensaba que "
           "esta era la mejor manera de guardar las cosas junto con los otros papeles."},
    {"it", "Il bibliotecario tiene ogni scheda in un lungo cassetto di legno, e i lettori che arrivano la mattina chiedono i "
           "libri che sono stati scritti prima della guerra. Quando comincia la pioggia restano vicino alla finestra e parlano "
           "di quello che hanno trovato. Nessuno sa quale scaffale verrà aperto dopo, ma c'è sempre qualcosa da leggere. Lei "
           "pensava che questo fosse il modo giusto di tenere le cose insieme agli altri fogli."},
    {"nl", "De bibliothecaris bewaart elke kaart in een lange houten lade, en de lezers die in de ochtend komen vragen naar de "
           "boeken die voor de oorlog zijn geschreven. Als de regen begint blijven ze bij het raam en praten over wat ze hebben "
           "gevonden. Niemand weet welke plank hierna wordt geopend, maar er is altijd iets om te lezen. Zij dacht dat dit de "
           "goede manier was om de dingen bij de andere papieren te houden."},
};

std::string lang_text(std::string_view s) {
  Cps f = case_fold(nfc(utf8_decode(s))), o = U" ";
  for (char32_t c : f) {
    Cls k = classify(c);
    if (k == Cls::Letter || k == Cls::Mark) o += c;
    else if (o.back() != U' ') o += U' ';
  }
  if (o.back() != U' ') o += U' ';
  return utf8_encode(o);
}

}  // namespace

std::vector<LangGuess> identify_language(std::string_view text) {
  struct Model { std::unordered_map<std::string, int> n; int total = 0; };
  static const auto models = [] {
    std::vector<Model> m;
    for (auto& l : kLangs) {
      Model x;
      for (auto& g : char_ngrams(lang_text(l.text), 3)) { x.n[g]++; x.total++; }
      m.push_back(std::move(x));
    }
    return m;
  }();
  std::vector<LangGuess> out;
  auto grams = char_ngrams(lang_text(text), 3);
  double best = -1e300;
  std::vector<double> lp;
  for (auto& m : models) {
    double s = 0;
    for (auto& g : grams) {
      auto it = m.n.find(g);
      s += std::log(((it == m.n.end() ? 0 : it->second) + 0.5) / (m.total + 0.5 * 20000));
    }
    lp.push_back(s);
    best = std::max(best, s);
  }
  double z = 0;
  for (double s : lp) z += std::exp(s - best);
  for (size_t i = 0; i < models.size(); i++) out.push_back({kLangs[i].name, std::exp(lp[i] - best) / z});
  std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.posterior > b.posterior; });
  return out;
}

}  // namespace cc
