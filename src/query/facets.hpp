// Sketches, aggregations, sorting and collapsing over a set of matching documents.
#pragma once
#include <string_view>

#include "query/search.hpp"

namespace cc {

// HyperLogLog with 2^p registers and the small-range (linear counting) correction.
class HyperLogLog {
 public:
  explicit HyperLogLog(int p = 12) : p_(p), reg_(size_t(1) << p, 0) {}
  void add(uint64_t hash);
  void merge(const HyperLogLog& o);
  double estimate() const;
  double standard_error() const;

 private:
  int p_;
  std::vector<uint8_t> reg_;
};

// Merging t-digest with the arcsine scale function.
class TDigest {
 public:
  explicit TDigest(double compression = 100) : c_(compression) {}
  void add(double x, double w = 1);
  void merge(const TDigest& o);
  double quantile(double q);
  double cdf(double x);
  double count() const { return total_ + pending_; }
  size_t centroids();

 private:
  struct C { double mean, w; };
  void compress();
  double c_, total_ = 0, pending_ = 0, min_ = 0, max_ = 0;
  std::vector<C> cs_, buf_;
};

struct FieldReader {
  const Snapshot& snap;
  std::optional<double> number(const std::string& field, uint32_t doc) const;
  std::vector<std::string> keywords(const std::string& field, uint32_t doc) const;
  std::optional<std::pair<double, double>> geo(const std::string& field, uint32_t doc) const;
};

// spec: {"name": {"terms": {"field": f, "size": n}, "aggs": {...}}, ...}. Kinds: terms, histogram {interval},
// date_histogram {interval: day|month|year}, ranges {edges: []}, stats, percentiles {percents: []}, cardinality, geo_grid {cells}.
// Nested "aggs" are allowed under every bucketing kind. Throws IndexError on a bad request.
Json aggregate(const Snapshot& s, const std::vector<uint32_t>& docs, const Json& spec);

struct SortKey {
  std::string field;  // "_score", "_doc" or a number/keyword field; missing values sort last
  bool descending = false;
};
std::vector<SortKey> parse_sort(const std::string& s);  // "year:desc,_score"
std::vector<Hit> sort_hits(const Snapshot& s, std::vector<Hit> hits, const std::vector<SortKey>& keys, size_t k, std::optional<uint32_t> after_doc = {});
// Keeps the best hit for each value of the field (hits without a value stand alone).
std::vector<Hit> collapse_hits(const Snapshot& s, const std::vector<Hit>& ranked, const std::string& field, size_t k);

}  // namespace cc
