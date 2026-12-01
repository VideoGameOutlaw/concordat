#include "fst/fst.hpp"

#include <algorithm>
#include <queue>

namespace cc {

// Node layout: varint(arc_count << 1 | final), [final_out], then per arc: label, varint(out), varint(address - target).
// Children are always written before their parents, so targets are earlier and traversal always terminates.

uint64_t FstBuilder::freeze(const Node& n) {
  ByteWriter sig;
  sig.varint(n.arcs.size() << 1 | (n.final ? 1 : 0));
  if (n.final) sig.varint(n.final_out);
  for (auto& a : n.arcs) {
    sig.u8(a.label);
    sig.varint(a.out);
    sig.varint(a.to);
  }
  std::string key(sig.out.begin(), sig.out.end());
  auto it = registry_.find(key);
  if (it != registry_.end()) return it->second;
  uint64_t at = data_.size();
  data_.varint(n.arcs.size() << 1 | (n.final ? 1 : 0));
  if (n.final) data_.varint(n.final_out);
  for (auto& a : n.arcs) {
    data_.u8(a.label);
    data_.varint(a.out);
    data_.varint(at - a.to);
  }
  registry_.emplace(std::move(key), at);
  return at;
}

void FstBuilder::unwind(size_t keep) {
  while (path_.size() > keep + 1) {
    uint64_t at = freeze(path_.back());
    path_.pop_back();
    path_.back().arcs.back().to = at;
  }
}

void FstBuilder::add(std::string_view key, uint64_t out) {
  if (any_ && key <= std::string_view(last_)) throw std::logic_error("fst keys must increase");
  size_t common = 0;
  while (common < key.size() && common < last_.size() && key[common] == last_[common]) common++;
  unwind(common);
  for (size_t i = 0; i < common; i++) {
    Arc& a = path_[i].arcs.back();
    uint64_t shared = std::min(a.out, out), rest = a.out - shared;
    a.out = shared;
    out -= shared;
    if (rest) {
      Node& n = path_[i + 1];
      for (auto& b : n.arcs) b.out += rest;
      if (n.final) n.final_out += rest;
    }
  }
  for (size_t i = common; i < key.size(); i++) {
    path_.back().arcs.push_back({uint8_t(key[i]), i == common ? out : 0, 0});
    path_.emplace_back();
  }
  path_.back().final = true;
  path_.back().final_out = key.size() == common ? out : 0;
  last_ = key;
  any_ = true;
}

void FstBuilder::finish(ByteWriter& w) {
  unwind(0);
  uint64_t root = any_ ? freeze(path_[0]) : 0;
  w.u8(any_ ? 1 : 0);
  w.varint(root);
  w.raw(data_.out);
}

Fst::Fst(Span s) {
  ByteReader r(s);
  empty_ = r.u8() == 0;
  root_ = size_t(r.varint());
  data_ = r.take(r.left());
  if (!empty_ && root_ >= data_.n) throw FormatError("fst root");
}

Fst::Node Fst::node(size_t at) const {
  ByteReader r(data_, at);
  Node n;
  uint64_t h = r.varint();
  n.final = h & 1;
  if (n.final) n.final_out = r.varint();
  size_t count = size_t(h >> 1);
  if (count > 256) throw FormatError("fst arc count");
  n.arcs.reserve(count);
  for (size_t i = 0; i < count; i++) {
    uint8_t l = r.u8();
    uint64_t o = r.varint(), d = r.varint();
    if (d == 0 || d > at) throw FormatError("fst target");
    if (i && l <= n.arcs.back().label) throw FormatError("fst arc order");
    n.arcs.push_back({l, o, at - size_t(d)});
  }
  return n;
}

std::optional<uint64_t> Fst::get(std::string_view key) const {
  if (empty_) return std::nullopt;
  size_t at = root_;
  uint64_t out = 0;
  for (size_t i = 0;; i++) {
    ByteReader r(data_, at);
    uint64_t h = r.varint();
    uint64_t fo = h & 1 ? r.varint() : 0;
    if (i == key.size()) return h & 1 ? std::optional(out + fo) : std::nullopt;
    bool hit = false;
    for (uint64_t k = h >> 1; k; k--) {
      uint8_t l = r.u8();
      uint64_t o = r.varint(), d = r.varint();
      if (l > uint8_t(key[i])) break;
      if (l != uint8_t(key[i])) continue;
      if (d == 0 || d > at) throw FormatError("fst target");
      out += o;
      at -= size_t(d);
      hit = true;
      break;
    }
    if (!hit) return std::nullopt;
  }
}

bool Fst::walk(size_t at, std::string& key, uint64_t out, std::string_view lo, std::string_view hi, const Visit& f) const {
  if (key.size() > 4096) throw FormatError("fst key too long");
  Node n = node(at);
  if (n.final && key >= lo) {
    if (!hi.empty() && std::string_view(key) >= hi) return false;
    if (!f(key, out + n.final_out)) return false;
  }
  for (auto& a : n.arcs) {
    key += char(a.label);
    size_t m = std::min(key.size(), lo.size());
    bool skip = std::string_view(key).substr(0, m) < lo.substr(0, m);
    if (!skip && !walk(a.to, key, out + a.out, lo, hi, f)) return false;
    key.pop_back();
  }
  return true;
}

void Fst::each(const Visit& f, std::string_view lo, std::string_view hi) const {
  if (empty_) return;
  std::string key;
  walk(root_, key, 0, lo, hi, f);
}

size_t Fst::intersect(Automaton& a, const Visit& f) const {
  if (empty_) return 0;
  struct Frame { Node n; size_t arc; int state; char32_t cp; int need; uint64_t out; };
  std::vector<Frame> st;
  std::string key;
  size_t touched = 1;
  auto push = [&](size_t at, int s, char32_t cp, int need, uint64_t out) {
    st.push_back({node(at), 0, s, cp, need, out});
    Frame& t = st.back();
    if (t.need == 0 && t.n.final && a.accept(s)) return f(key, out + t.n.final_out);
    return true;
  };
  if (!push(root_, a.start(), 0, 0, 0)) return touched;
  while (!st.empty()) {
    Frame& t = st.back();
    if (t.arc == t.n.arcs.size()) {
      st.pop_back();
      if (!st.empty()) key.pop_back();
      continue;
    }
    Arc arc = t.n.arcs[t.arc++];
    uint8_t b = arc.label;
    int s = t.state, need = t.need;
    char32_t cp = t.cp;
    uint64_t out = t.out + arc.out;
    if (need == 0) {
      if (b < 0x80) cp = b;
      else if (b >= 0xF0) { cp = b & 7; need = 3; }
      else if (b >= 0xE0) { cp = b & 15; need = 2; }
      else if (b >= 0xC0) { cp = b & 31; need = 1; }
      else cp = 0xFFFD;
      if (need == 0) s = a.step(s, cp);
    } else {
      cp = cp << 6 | (b & 63);
      if (--need == 0) s = a.step(s, cp);
    }
    if (s < 0) continue;
    if (st.size() > 4096) throw FormatError("fst key too long");
    key += char(b);
    touched++;
    if (!push(arc.to, s, cp, need, out)) return touched;
  }
  return touched;
}

std::vector<std::pair<std::string, uint64_t>> Fst::best(std::string_view prefix, size_t k, size_t* expanded) const {
  std::vector<std::pair<std::string, uint64_t>> res;
  if (empty_ || !k) return res;
  size_t at = root_;
  uint64_t out = 0;
  for (char c : prefix) {
    Node n = node(at);
    bool hit = false;
    for (auto& a : n.arcs)
      if (a.label == uint8_t(c)) { out += a.out; at = a.to; hit = true; }
    if (!hit) return res;
  }
  struct Item { uint64_t out; std::string key; bool done; size_t at; };
  auto worse = [](const Item& a, const Item& b) {
    if (a.out != b.out) return a.out > b.out;
    if (a.key != b.key) return a.key > b.key;
    return a.done < b.done;
  };
  std::priority_queue<Item, std::vector<Item>, decltype(worse)> q(worse);
  q.push({out, std::string(prefix), false, at});
  while (!q.empty() && res.size() < k) {
    Item it = q.top();
    q.pop();
    if (it.done) { res.emplace_back(it.key, it.out); continue; }
    if (expanded) ++*expanded;
    Node n = node(it.at);
    if (n.final) q.push({it.out + n.final_out, it.key, true, 0});
    for (auto& a : n.arcs) q.push({it.out + a.out, it.key + char(a.label), false, a.to});
  }
  return res;
}

}  // namespace cc
