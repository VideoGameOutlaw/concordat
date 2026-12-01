// Executing queries over a snapshot.
#pragma once
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>

#include "index/index.hpp"
#include "query/ast.hpp"
#include "rank/similarity.hpp"

namespace cc {

// The five ways to evaluate a disjunction. All return the same top-k, bit for bit.
enum class Algo { Exhaustive, TermAtATime, MaxScore, Wand, BlockMaxWand };
std::optional<Algo> algo_named(const std::string& s);

struct Hit {
  uint32_t doc = 0;
  double score = 0;
  bool operator==(const Hit&) const = default;
};
inline bool better(const Hit& a, const Hit& b) { return a.score != b.score ? a.score > b.score : a.doc < b.doc; }

struct SearchStats {
  size_t scored = 0;          // documents fully scored
  size_t blocks_decoded = 0;  // postings blocks decoded by scored terms
  size_t blocks_total = 0;
};

struct SearchOptions {
  SimConfig sim;
  Algo algo = Algo::BlockMaxWand;
  bool optimize = true;
  std::optional<Hit> after;  // cursor: only results strictly worse than this
};

// A document iterator with scores. doc == kNoDoc when exhausted; created positioned on its first document.
struct Scorer {
  uint32_t doc = kNoDoc;
  virtual ~Scorer() = default;
  virtual void next() = 0;
  virtual void advance(uint32_t target) = 0;  // to the first document >= target (target > doc)
  virtual double score() = 0;
  virtual size_t cost() const = 0;
  virtual double max_score() const { return std::numeric_limits<double>::infinity(); }
  // Bound on scores of documents in [target, end]; end is returned through the argument.
  virtual double block_max(uint32_t, uint32_t& end) { end = kNoDoc; return max_score(); }
  virtual void add_stats(SearchStats&) const {}
};
using ScorerPtr = std::unique_ptr<Scorer>;

class TopK {
 public:
  explicit TopK(size_t k) : k_(k) {}
  // A new document (higher number than any before) enters only with a strictly greater score.
  double threshold() const { return h_.size() < k_ ? -1 : h_.front().score; }
  void push(Hit h);
  std::vector<Hit> sorted();

 private:
  size_t k_;
  std::vector<Hit> h_;
};

class Searcher {
 public:
  // `corpus` supplies collection statistics, term expansion, joins and nearest-neighbour cut-offs; a shard passes all shards.
  explicit Searcher(SnapshotPtr snap, SearchOptions o = {}, std::vector<SnapshotPtr> corpus = {});
  std::vector<Hit> search(const QPtr& q, size_t k, SearchStats* st = nullptr);
  std::vector<Hit> all(const QPtr& q);  // every match with its score, by document
  size_t count(const QPtr& q);
  Json explain(const QPtr& q, uint32_t doc);
  QPtr prepare(const QPtr& q);  // expands multi-term and join queries, optimises
  TermStats stats(const std::string& field, const std::string& term);
  const Snapshot& snapshot() const { return *snap_; }
  const SearchOptions& options() const { return opt_; }
  std::vector<std::string> expand(const Query& q);  // terms of a prefix, wildcard, regex, range or fuzzy query
  ScorerPtr scorer(const Query& q, const SegmentView& seg, double boost = 1);

 private:
  void run(const Query& q, const SegmentView& v, TopK& top, SearchStats* st);
  void disjunction(std::vector<ScorerPtr>& s, std::vector<ScorerPtr>& nots, const SegmentView& v, TopK& top, SearchStats* st);
  void taat(std::vector<ScorerPtr>& s, std::vector<ScorerPtr>& nots, const SegmentView& v, TopK& top, SearchStats* st);
  bool accept(uint32_t global, double score, TopK& top) const;
  Similarity sim(const std::string& f, const std::string& t, double boost);
  QPtr rewrite(const QPtr& q);
  std::map<std::string, double> join(const Query& q);
  SnapshotPtr snap_;
  SearchOptions opt_;
  std::vector<SnapshotPtr> corpus_;
  std::map<std::pair<std::string, std::string>, TermStats> cache_;
  // Results of join and nearest-neighbour queries, by rewritten node.
  std::map<const Query*, std::map<std::string, double>> joins_;
  std::map<const Query*, std::map<uint32_t, double>> near_;
  std::vector<QPtr> keep_;
};

// All spans (start, end) a span query matches in one document, given the positions of its leaf terms.
using SpanList = std::vector<std::pair<uint32_t, uint32_t>>;
using PositionsOf = std::function<std::vector<uint32_t>(const std::string& term)>;
SpanList spans_of(const Query& q, const PositionsOf& pos);
void span_terms(const Query& q, std::vector<std::pair<std::string, std::string>>& out);  // distinct (field, term)

// Number of first-term positions that take part in a match of the phrase within the slop.
uint32_t phrase_freq(const std::vector<std::vector<uint32_t>>& pos, const std::vector<uint32_t>& offs, int slop,
                     const std::vector<int>& same, std::vector<std::vector<uint32_t>>* used = nullptr);
std::vector<int> repeat_groups(const std::vector<std::string>& terms);

// Terms of a prefix, wildcard, regex or range query in one term dictionary.
void each_term(const Query& q, const Fst& fst, const Fst::Visit& f);

}  // namespace cc
