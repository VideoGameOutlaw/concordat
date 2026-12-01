// Minimal acyclic finite-state transducer: sorted byte strings to 64-bit outputs, built incrementally and
// serialised as it is minimised. Outputs are pushed as far towards the root as they go (the shared part of two
// outputs is their minimum), so equal suffixes with equal residual outputs share states.
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/bytes.hpp"

namespace cc {

class FstBuilder {
 public:
  void add(std::string_view key, uint64_t out);  // keys strictly increasing
  void finish(ByteWriter& w);
  size_t states() const { return registry_.size(); }

 private:
  struct Arc { uint8_t label; uint64_t out; uint64_t to; };
  struct Node { bool final = false; uint64_t final_out = 0; std::vector<Arc> arcs; };
  uint64_t freeze(const Node& n);
  void unwind(size_t keep);
  ByteWriter data_;
  std::vector<Node> path_{Node{}};
  std::string last_;
  bool any_ = false;
  std::unordered_map<std::string, uint64_t> registry_;
};

// Deterministic automaton over code points, driven by the intersection. State -1 is dead.
struct Automaton {
  virtual ~Automaton() = default;
  virtual int start() = 0;
  virtual int step(int state, char32_t c) = 0;
  virtual bool accept(int state) = 0;
};

class Fst {
 public:
  struct Arc { uint8_t label; uint64_t out; size_t to; };
  struct Node { bool final = false; uint64_t final_out = 0; std::vector<Arc> arcs; };
  Fst() = default;
  explicit Fst(Span s);
  std::optional<uint64_t> get(std::string_view key) const;
  size_t root() const { return root_; }
  Node node(size_t at) const;
  size_t bytes() const { return data_.n; }
  // Visits keys in order; lo inclusive, hi exclusive ("" = unbounded). The callback returns false to stop.
  using Visit = std::function<bool(const std::string&, uint64_t)>;
  void each(const Visit& f, std::string_view lo = {}, std::string_view hi = {}) const;
  // Keys accepted by the automaton, in order. Reports the number of transducer states touched.
  size_t intersect(Automaton& a, const Visit& f) const;
  // The k keys under a prefix with the smallest outputs (ties by key), best first, expanding as little as possible.
  std::vector<std::pair<std::string, uint64_t>> best(std::string_view prefix, size_t k, size_t* expanded = nullptr) const;

 private:
  bool walk(size_t at, std::string& key, uint64_t out, std::string_view lo, std::string_view hi, const Visit& f) const;
  Span data_;
  size_t root_ = 0;
  bool empty_ = true;
};

}  // namespace cc
