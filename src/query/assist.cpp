#include "query/assist.hpp"

#include <algorithm>
#include <cmath>

#include "text/unicode.hpp"

namespace cc {

std::vector<Mark> highlight(Searcher& s, const QPtr& q, uint32_t doc, const std::string& field) {
  std::vector<Mark> o;
  Json j = Json::parse(s.snapshot().source(doc));
  const Json* v = j.get(field);
  if (!v || v->kind != Json::Str) return o;
  Analyzer an(s.snapshot().cfg.analyzer);
  auto toks = an.analyze(v->str);
  std::map<std::string, std::vector<uint32_t>> at;
  for (auto& t : toks) at[t.term].push_back(t.pos);
  std::set<uint32_t> hit;
  auto all_of = [&](const std::string& t) { if (auto it = at.find(t); it != at.end()) hit.insert(it->second.begin(), it->second.end()); };
  auto where = [&](const std::string& t) { auto it = at.find(t); return it == at.end() ? std::vector<uint32_t>{} : it->second; };
  auto bytes_of = [&](size_t b, size_t e) { o.push_back({uint32_t(b), uint32_t(e)}); };
  std::function<void(const Query&)> go = [&](const Query& n) {
    bool mine = n.field == field;
    switch (n.kind) {
      case Query::Term: if (mine) all_of(n.text); break;
      case Query::Phrase:
        if (mine) {
          std::vector<std::vector<uint32_t>> pos, used;
          for (auto& t : n.terms) pos.push_back(where(t));
          if (std::none_of(pos.begin(), pos.end(), [](auto& p) { return p.empty(); })) phrase_freq(pos, n.offsets, n.n, repeat_groups(n.terms), &used);
          for (auto& u : used) hit.insert(u.begin(), u.end());
        }
        break;
      case Query::Prefix: case Query::Wildcard: case Query::Regex: case Query::TermRange: case Query::Fuzzy:
        if (mine) for (auto& t : s.expand(n)) all_of(t);
        break;
      case Query::SpanNear: case Query::SpanFirst: case Query::SpanNot: case Query::SpanOr: case Query::SpanTerm: {
        std::vector<std::pair<std::string, std::string>> terms;
        span_terms(n, terms);
        if (terms.empty() || terms[0].first != field) break;
        for (auto& [a, b] : spans_of(n, where))
          for (auto& [f, t] : terms) for (uint32_t p : where(t)) if (p >= a && p < b) hit.insert(p);
        break;
      }
      case Query::Substring:
        if (mine) for (size_t i = v->str.find(n.text); i != std::string::npos; i = v->str.find(n.text, i + n.text.size())) bytes_of(i, i + n.text.size());
        break;
      case Query::Bool:
        for (size_t i = 0; i < n.kids.size(); i++) if (n.occ[i] != Occur::Not) go(*n.kids[i]);
        break;
      case Query::HasChild: case Query::HasParent: break;
      default: for (auto& k : n.kids) go(*k);
    }
  };
  go(*q);
  for (auto& t : toks) if (hit.count(t.pos)) o.push_back({t.begin, t.end});
  std::sort(o.begin(), o.end(), [](auto& a, auto& b) { return a.begin != b.begin ? a.begin < b.begin : a.end > b.end; });
  std::vector<Mark> m;
  for (auto& x : o) {
    if (!m.empty() && x.begin < m.back().end) m.back().end = std::max(m.back().end, x.end);
    else m.push_back(x);
  }
  return m;
}

std::string snippet(const std::string& text, const std::vector<Mark>& marks, size_t width, const std::string& open, const std::string& close) {
  auto words = segment_words(text);
  size_t bb = 0, be = std::min(text.size(), width);
  std::pair<size_t, size_t> best{0, 0};
  // Candidate windows start at a word and stop at the last word that fits.
  for (size_t i = 0, j = 0; i < words.size(); i++) {
    j = std::max(j, i);
    while (j + 1 < words.size() && words[j + 1].end - words[i].begin <= width) j++;
    std::set<std::string> distinct;
    size_t n = 0;
    for (auto& m : marks)
      if (m.begin >= words[i].begin && m.end <= words[j].end) { distinct.insert(text.substr(m.begin, m.end - m.begin)); n++; }
    std::pair<size_t, size_t> sc{distinct.size(), n};
    if (i == 0 || sc > best) { best = sc; bb = words[i].begin; be = words[j].end; }
  }
  if (bb > 0 && words.size() && bb == words[0].begin) bb = 0;
  std::string o = bb > 0 ? "... " : "";
  size_t at = bb;
  for (auto& m : marks) {
    if (m.begin < bb || m.end > be) continue;
    o += text.substr(at, m.begin - at) + open + text.substr(m.begin, m.end - m.begin) + close;
    at = m.end;
  }
  o += text.substr(at, be - at);
  bool tail = !words.empty() && be < words.back().end;
  return o + (tail ? " ..." : text.substr(be, text.size() - be));
}

QPtr more_like_this(Searcher& s, uint32_t doc, const std::string& field, size_t max_terms, double min_df) {
  Json j = Json::parse(s.snapshot().source(doc));
  const Json* v = j.get(field);
  if (!v || v->kind != Json::Str) return make_query(Query::None);
  std::map<std::string, double> tf;
  for (auto& t : Analyzer(s.snapshot().cfg.analyzer).analyze(v->str)) tf[t.term]++;
  std::vector<std::pair<double, std::string>> w;
  for (auto& [t, f] : tf) {
    TermStats st = s.stats(field, t);
    if (st.df < min_df || is_stop_word(t)) continue;
    w.push_back({f * std::log((st.docs + 1) / (st.df + 0.5)), t});
  }
  std::sort(w.begin(), w.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
  if (w.size() > max_terms) w.resize(max_terms);
  if (w.empty()) return make_query(Query::None);
  std::vector<std::pair<Occur, QPtr>> c;
  for (auto& [x, t] : w) {
    auto q = make_query(Query::Term, field, t);
    q->boost = x / w[0].first;
    c.push_back({Occur::Should, q});
  }
  c.push_back({Occur::Not, make_query(Query::Term, "id", s.snapshot().id(doc))});
  return make_bool(c);
}

// --- suggestion ---

Suggester::Suggester(const std::map<std::string, uint64_t>& weights) {
  for (auto& [t, w] : weights) { top_ = std::max(top_, w); total_ += double(w); }
  FstBuilder b;
  for (auto& [t, w] : weights) b.add(t, top_ - w);
  ByteWriter w;
  b.finish(w);
  data_ = std::move(w.out);
  fst_ = Fst(data_);
}

Suggester Suggester::of_field(const Snapshot& s, const std::string& field) {
  std::map<std::string, uint64_t> m;
  for (auto& v : s.segs) {
    int f = v.seg->field(field);
    if (f < 0) continue;
    FieldType t = v.seg->fields()[size_t(f)].type;
    if (t != FieldType::Text && t != FieldType::Keyword) continue;
    v.seg->terms(size_t(f)).each([&](const std::string& w, uint64_t off) {
      m[w] += v.seg->postings_at(size_t(f), off).cf;
      return true;
    });
  }
  return Suggester(m);
}

std::vector<Suggester::Item> Suggester::complete(const std::string& prefix, size_t k, size_t* expanded) const {
  std::vector<Item> o;
  for (auto& [t, c] : fst_.best(prefix, k, expanded)) o.push_back({t, top_ - c});
  return o;
}

std::map<std::string, double> Suggester::counts() const {
  std::map<std::string, double> m;
  fst_.each([&](const std::string& t, uint64_t c) { m[t] = double(top_ - c); return true; });
  return m;
}

namespace {
bool near_keys(char32_t a, char32_t b) {
  static const char* rows[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
  int ra = -1, ca = 0, rb = -1, cb = 0;
  for (int r = 0; r < 3; r++)
    for (int c = 0; rows[r][c]; c++) {
      if (char32_t(rows[r][c]) == a) { ra = r; ca = c; }
      if (char32_t(rows[r][c]) == b) { rb = r; cb = c; }
    }
  return ra >= 0 && rb >= 0 && std::abs(ra - rb) <= 1 && std::abs(ca - cb) <= 1;
}
}  // namespace

double edit_cost(const std::u32string& a, const std::u32string& b) {
  std::vector<std::vector<double>> d(a.size() + 1, std::vector<double>(b.size() + 1, 1e9));
  d[0][0] = 0;
  for (size_t i = 0; i <= a.size(); i++)
    for (size_t j = 0; j <= b.size(); j++) {
      double& x = d[i][j];
      if (i) x = std::min(x, d[i - 1][j] + (i > 1 && a[i - 1] == a[i - 2] ? 0.6 : 1.0));  // dropped letter
      if (j) x = std::min(x, d[i][j - 1] + (j > 1 && b[j - 1] == b[j - 2] ? 0.6 : 1.0));  // extra letter
      if (i && j) x = std::min(x, d[i - 1][j - 1] + (a[i - 1] == b[j - 1] ? 0 : near_keys(a[i - 1], b[j - 1]) ? 0.8 : 1.1));
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) x = std::min(x, d[i - 2][j - 2] + 0.7);
    }
  return d[a.size()][b.size()];
}

std::vector<std::pair<std::string, double>> Suggester::correct(const std::string& word, size_t k, int max_edits) const {
  auto typed = utf8_decode(word);
  LevAutomaton a(typed, max_edits, true);
  std::vector<std::pair<std::string, double>> o;
  fst_.intersect(a, [&](const std::string& t, uint64_t c) {
    double prior = std::log((double(top_ - c) + 0.5) / (total_ + 1));
    o.push_back({t, prior - 6.0 * edit_cost(utf8_decode(t), typed)});
    return true;
  });
  std::sort(o.begin(), o.end(), [](auto& x, auto& y) { return x.second != y.second ? x.second > y.second : x.first < y.first; });
  if (o.size() > k) o.resize(k);
  return o;
}

// --- percolation ---

Percolator::Percolator(Config cfg) : cfg_(std::move(cfg)) {
  if (cfg_.fields.empty()) cfg_.fields = {{"id", FieldType::Keyword, 0}};
}

namespace {
// A set of "field\x01term" keys one of which any matching document must contain, or nothing if there is no such set.
std::optional<std::set<std::string>> cover(const Query& q) {
  auto key = [](const std::string& f, const std::string& t) { return f + "\x01" + t; };
  switch (q.kind) {
    case Query::None: return std::set<std::string>{};
    case Query::Term: case Query::SpanTerm: return std::set<std::string>{key(q.field, q.text)};
    case Query::Phrase: return std::set<std::string>{key(q.field, q.terms[0])};
    case Query::SpanNear: case Query::SpanFirst: case Query::SpanNot: case Query::Const: case Query::Func: return cover(*q.kids[0]);
    case Query::SpanOr: case Query::DisMax: {
      std::set<std::string> o;
      for (auto& k : q.kids) {
        auto c = cover(*k);
        if (!c) return c;
        o.insert(c->begin(), c->end());
      }
      return o;
    }
    case Query::Bool: {
      std::optional<std::set<std::string>> best;
      bool req = false;
      std::set<std::string> sh;
      bool sh_ok = true;
      for (size_t i = 0; i < q.kids.size(); i++) {
        if (q.occ[i] == Occur::Not) continue;
        auto c = cover(*q.kids[i]);
        if (q.occ[i] == Occur::Should) {
          if (c) sh.insert(c->begin(), c->end()); else sh_ok = false;
          continue;
        }
        req = true;
        if (c && (!best || c->size() < best->size())) best = c;
      }
      if (best) return best;
      if (!req && sh_ok) return sh;
      return std::nullopt;
    }
    default: return std::nullopt;
  }
}
}  // namespace

void Percolator::add(const std::string& name, const std::string& query) {
  QPtr q = parse_query(query, cfg_);
  std::function<void(const Query&)> forbid = [&](const Query& n) {
    if (n.kind == Query::HasChild || n.kind == Query::HasParent || n.kind == Query::Knn) throw QueryError("joins and nearest-neighbour queries cannot be percolated", 0, query);
    for (auto& k : n.kids) forbid(*k);
  };
  forbid(*q);
  size_t i = entries_.size();
  entries_.push_back({name, q});
  auto c = cover(*q);
  if (!c) always_.push_back(i);
  else for (auto& k : *c) by_term_[k].push_back(i);
}

std::vector<std::string> Percolator::match(const Json& doc, size_t* candidates) const {
  SegmentData d;
  Config cfg = cfg_;
  d.add(doc, 0, cfg, Analyzer(cfg.analyzer));
  d.fields.resize(cfg.fields.size());
  std::set<size_t> cand(always_.begin(), always_.end());
  for (size_t f = 0; f < d.fields.size(); f++)
    for (auto& [t, td] : d.fields[f].terms)
      if (auto it = by_term_.find(cfg.fields[f].name + "\x01" + t); it != by_term_.end()) cand.insert(it->second.begin(), it->second.end());
  if (candidates) *candidates = cand.size();
  auto snap = std::make_shared<Snapshot>();
  snap->cfg = cfg;
  snap->segs.push_back({std::make_shared<Segment>(write_segment(d, cfg)), nullptr, 0});
  snap->max_doc = 1;
  Searcher s(snap);
  std::vector<std::string> o;
  for (size_t i : cand) if (s.count(entries_[i].q)) o.push_back(entries_[i].name);
  return o;
}

}  // namespace cc
