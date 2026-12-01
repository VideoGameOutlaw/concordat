// The query tree and the parser.
#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "fst/automata.hpp"
#include "index/segment.hpp"

namespace cc {

struct Query;
using QPtr = std::shared_ptr<Query>;

enum class Occur : uint8_t { Must, Should, Not, Filter };

struct Query {
  enum Kind {
    None, All, Term, Phrase, Prefix, Wildcard, Fuzzy, Regex, TermRange, NumRange, GeoDist, GeoBox, Exists, Bool, Const, Func,
    DisMax, SpanTerm, SpanNear, SpanFirst, SpanNot, SpanOr, Knn, HasChild, HasParent, Substring, Grep
  } kind = None;
  std::string field, text;
  std::vector<std::string> terms;   // Phrase
  std::vector<uint32_t> offsets;    // Phrase: relative position of each term
  int n = 0;                        // slop, edits, span end, minimum should, k
  bool flag = false;                // SpanNear: ordered
  double lo = 0, hi = 0, a = 0, b = 0;  // ranges; geo: (lo, hi) = lat, (a, b) = lon or (lat, lon, km)
  bool inc_lo = true, inc_hi = true;
  std::string tlo, thi;             // TermRange; empty = open
  double boost = 1;
  std::vector<QPtr> kids;
  std::vector<Occur> occ;           // Bool
  std::vector<float> vec;
  RegexTree tree;                   // Regex, Grep, Wildcard
};

QPtr make_query(Query::Kind k, std::string field = {}, std::string text = {});
QPtr make_bool(std::vector<std::pair<Occur, QPtr>> c, int min_should = 0);
std::string to_string(const Query& q);
bool is_span(const Query& q);

struct QueryError : std::runtime_error {
  size_t pos;
  std::string query;
  QueryError(const std::string& m, size_t p, std::string q = {}) : std::runtime_error(m), pos(p), query(std::move(q)) {}
  std::string pretty() const;  // message, the query and a caret
};

struct ParseOptions {
  std::vector<std::string> default_fields;  // empty: every text field
  bool default_and = false;
  const Synonyms* synonyms = nullptr;
};

QPtr parse_query(std::string_view s, const Config& cfg, const ParseOptions& o = {});
std::optional<double> parse_date(std::string_view s);  // YYYY, YYYY-MM or YYYY-MM-DD to seconds since 1970
std::string date_string(double seconds);               // YYYY-MM-DD

// Score-preserving rewrites: single-clause unwrapping, constant folding of empty clauses, flattening of leading nested
// conjunctions, duplicate filter removal. Results and scores are bit-identical.
QPtr optimize(const QPtr& q);

}  // namespace cc
