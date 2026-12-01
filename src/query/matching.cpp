// Phrase and span matching inside one document.
#include <algorithm>
#include <array>
#include <functional>
#include <set>

#include "query/search.hpp"

namespace cc {

// Terms that occur more than once in the phrase share a group number; the others get -1.
std::vector<int> repeat_groups(const std::vector<std::string>& t) {
  std::vector<int> g;
  for (auto& x : t) {
    bool repeated = std::count(t.begin(), t.end(), x) > 1;
    g.push_back(repeated ? int(std::find(t.begin(), t.end(), x) - t.begin()) : -1);
  }
  return g;
}

uint32_t phrase_freq(const std::vector<std::vector<uint32_t>>& pos, const std::vector<uint32_t>& offs, int slop,
                     const std::vector<int>& same, std::vector<std::vector<uint32_t>>* used) {
  size_t n = pos.size();
  uint32_t freq = 0;
  std::vector<uint32_t> pick(n);
  // Choose positions for terms i.. inside the window [w, w + slop] of adjusted positions, distinct for repeated terms.
  std::function<bool(size_t, int64_t)> place = [&](size_t i, int64_t w) {
    if (i == n) return true;
    auto& v = pos[i];
    int64_t lo = w + offs[i], hi = w + slop + offs[i];
    auto it = std::lower_bound(v.begin(), v.end(), lo, [](uint32_t a, int64_t b) { return int64_t(a) < b; });
    for (; it != v.end() && int64_t(*it) <= hi; ++it) {
      bool clash = false;
      if (same[i] >= 0) for (size_t j = 0; j < i; j++) clash |= same[j] == same[i] && pick[j] == *it;
      if (clash) continue;
      pick[i] = *it;
      if (place(i + 1, w)) return true;
      if (same[i] < 0) return false;  // an independent term: another position cannot help the rest
    }
    return false;
  };
  for (uint32_t p0 : pos[0]) {
    pick[0] = p0;
    int64_t a0 = int64_t(p0) - offs[0];
    for (int64_t w = a0 - slop; w <= a0; w++)
      if (place(1, w)) {
        freq++;
        if (used) used->push_back(pick);
        break;
      }
  }
  return freq;
}

SpanList spans_of(const Query& q, const PositionsOf& pos) {
  SpanList o;
  switch (q.kind) {
    case Query::SpanTerm:
      for (uint32_t p : pos(q.text)) o.push_back({p, p + 1});
      return o;
    case Query::SpanOr:
      for (auto& k : q.kids) { auto s = spans_of(*k, pos); o.insert(o.end(), s.begin(), s.end()); }
      break;
    case Query::SpanFirst:
      for (auto& s : spans_of(*q.kids[0], pos)) if (s.second <= uint32_t(q.n)) o.push_back(s);
      break;
    case Query::SpanNot: {
      auto b = spans_of(*q.kids[1], pos);
      for (auto& s : spans_of(*q.kids[0], pos))
        if (std::none_of(b.begin(), b.end(), [&](auto& x) { return x.first < s.second && s.first < x.second; })) o.push_back(s);
      break;
    }
    case Query::SpanNear: {
      std::vector<SpanList> l;
      for (auto& k : q.kids) { l.push_back(spans_of(*k, pos)); if (l.back().empty()) return o; }
      // Partial matches are kept only while their gaps can still fit: gap = (end - start) - total length.
      std::vector<size_t> order(l.size());
      for (size_t i = 0; i < order.size(); i++) order[i] = i;
      do {
        std::set<std::array<uint32_t, 3>> cur;  // start, end, covered
        for (auto& s : l[order[0]]) cur.insert({s.first, s.second, s.second - s.first});
        for (size_t i = 1; i < order.size() && !cur.empty(); i++) {
          std::set<std::array<uint32_t, 3>> nx;
          for (auto& c : cur)
            for (auto& s : l[order[i]]) {
              if (s.first < c[1]) continue;
              uint32_t cover = c[2] + s.second - s.first;
              if (s.second - c[0] - cover <= uint32_t(q.n)) nx.insert({c[0], s.second, cover});
            }
          cur = std::move(nx);
        }
        for (auto& c : cur) o.push_back({c[0], c[1]});
      } while (!q.flag && std::next_permutation(order.begin(), order.end()));
      break;
    }
    default: break;
  }
  std::sort(o.begin(), o.end());
  o.erase(std::unique(o.begin(), o.end()), o.end());
  return o;
}

void span_terms(const Query& q, std::vector<std::pair<std::string, std::string>>& out) {
  if (q.kind == Query::SpanTerm) {
    std::pair<std::string, std::string> t{q.field, q.text};
    if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
  }
  for (auto& k : q.kids) span_terms(*k, out);
}

void TopK::push(Hit h) {
  if (!k_) return;
  if (h_.size() < k_) {
    h_.push_back(h);
    std::push_heap(h_.begin(), h_.end(), better);
  } else if (better(h, h_.front())) {
    std::pop_heap(h_.begin(), h_.end(), better);
    h_.back() = h;
    std::push_heap(h_.begin(), h_.end(), better);
  }
}

std::vector<Hit> TopK::sorted() {
  std::sort(h_.begin(), h_.end(), better);
  return h_;
}

}  // namespace cc
