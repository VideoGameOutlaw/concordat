// Immutable segments. SegmentData is the in-memory form (the memtable, and the merge target); write_segment turns it
// into one checksummed file; Segment reads that file.
#pragma once
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/bytes.hpp"
#include "core/codecs.hpp"
#include "core/json.hpp"
#include "fst/fst.hpp"
#include "succinct/bkd.hpp"
#include "succinct/fm.hpp"
#include "text/analyzer.hpp"
#include "vector/ann.hpp"

namespace cc {

enum class FieldType : uint8_t { Text = 0, Keyword = 1, Number = 2, Geo = 3, Vector = 4 };
const char* type_name(FieldType t);

struct FieldDef {
  std::string name;
  FieldType type;
  uint32_t dim = 0;
};

struct Config {
  AnalyzerConfig analyzer;
  bool trigrams = false, fm = false;
  std::vector<std::string> keyword_fields;  // strings in these fields are not analysed
  std::vector<FieldDef> fields;             // grows as documents introduce fields; field 0 is always "id"
  int field(const std::string& name) const;
  void encode(ByteWriter& w) const;
  static Config decode(ByteReader& r);
};

struct IndexError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Pos {
  uint32_t pos, begin, end;
  bool operator==(const Pos&) const = default;
};

struct TermData {
  U32s docs, freqs;
  std::vector<Pos> pos;  // concatenated, freqs[i] entries per document (text fields only)
};

struct FieldData {
  std::map<std::string, TermData> terms;
  U32s lengths;                                          // text: token count per document
  std::map<uint32_t, double> numbers;
  std::map<uint32_t, std::pair<double, double>> geo;     // lat, lon
  std::map<uint32_t, std::vector<float>> vectors;
  std::map<uint32_t, std::string> raw;                   // text, when trigrams or the FM-index are on
};

struct SegmentData {
  uint32_t docs = 0;
  std::vector<FieldData> fields;
  std::vector<std::string> source;
  std::vector<uint64_t> seq;
  size_t bytes = 0;
  // Adds one JSON object; extends cfg with new fields. Throws IndexError (leaving the data untouched) on bad input.
  uint32_t add(const Json& doc, uint64_t seqno, Config& cfg, const Analyzer& an);
};

// (frequency, length) pairs, strictly increasing in both: any document in the block has some pair with freq >= its
// freq and length <= its length, so a score monotone in both is bounded by the maximum over the pairs.
struct Impact {
  uint32_t freq, len;
};
using Impacts = std::vector<Impact>;
Impacts pareto(Impacts all, size_t cap = 8);

constexpr size_t kBlock = 128;
constexpr uint32_t kNoDoc = UINT32_MAX;

Bytes write_segment(const SegmentData& d, const Config& cfg);

class Segment;

// Cursor over one term's postings in one segment.
class Postings {
 public:
  Postings() = default;
  Postings(Span list, Span positions, size_t at, uint32_t max_doc, bool has_pos);
  uint32_t df = 0;
  uint64_t cf = 0;
  Impacts impacts;  // of the whole list
  uint32_t doc() const { return doc_; }
  uint32_t freq() { load_freqs(); return freqs_[at_]; }
  uint32_t next();
  uint32_t advance(uint32_t target);
  const Pos* positions(size_t& n);
  // Moves only the skip cursor: afterwards block_last/block_impacts describe the block that would hold `target`.
  void shallow(uint32_t target);
  uint32_t block_last() const { return sblock_ < blocks_ ? last(sblock_) : kNoDoc; }
  const Impacts& block_impacts();
  size_t shallow_block() const { return sblock_; }
  size_t blocks() const { return blocks_; }
  size_t blocks_decoded = 0;

 private:
  uint32_t last(size_t b) const;
  size_t seek(size_t from, uint32_t target) const;
  void load(size_t b);
  void load_freqs();
  Span docs_, pos_, t_last_, t_doc_, t_pos_, t_imp_, l1_, imp_;
  size_t blocks_ = 0, block_ = SIZE_MAX, sblock_ = 0, at_ = 0, pos_at_ = SIZE_MAX, freq_pos_ = 0;
  bool freqs_ready_ = false, has_pos_ = false;
  uint32_t doc_ = kNoDoc, max_doc_ = 0;
  U32s block_docs_, freqs_;
  std::vector<Pos> block_pos_;
  std::vector<size_t> pos_start_;
  Impacts cur_imp_;
  size_t cur_imp_block_ = SIZE_MAX;
};

struct NumColumn {
  bool present = false;
  std::vector<uint64_t> has;
  PackedReader vals;
  double base = 0, step = 1;
  bool raw = false;
  std::optional<double> get(uint32_t doc) const;
};

struct KeyColumn {
  std::vector<std::string> dict;
  PackedReader starts, ords;
  std::vector<uint32_t> get(uint32_t doc) const;
};

class Segment {
 public:
  explicit Segment(Bytes file);
  uint32_t docs() const { return docs_; }
  const std::vector<FieldDef>& fields() const { return fields_; }
  int field(const std::string& name) const;
  const Fst& terms(size_t f) const { return fields_data_[f].fst; }
  std::optional<Postings> postings(size_t f, std::string_view term) const;
  Postings postings_at(size_t f, uint64_t off) const;
  uint32_t length(size_t f, uint32_t doc) const { return fields_data_[f].lengths.count ? uint32_t(fields_data_[f].lengths.get(doc)) : 0; }
  uint64_t total_length(size_t f) const { return fields_data_[f].total; }
  uint32_t docs_with(size_t f) const { return fields_data_[f].with; }
  const NumColumn& numbers(size_t f) const { return fields_data_[f].num; }
  const KeyColumn& keywords(size_t f) const { return fields_data_[f].key; }
  const Bkd& bkd(size_t f) const { return fields_data_[f].bkd; }
  std::optional<std::pair<double, double>> geo(size_t f, uint32_t doc) const;  // as indexed (quantised)
  const Hnsw* hnsw(size_t f) const { return fields_data_[f].hnsw.get(); }
  const U32s& vector_docs(size_t f) const { return fields_data_[f].vec_docs; }
  const FmIndex* fm(size_t f) const { return fields_data_[f].fm.get(); }
  bool has_grams(size_t f) const { return fields_data_[f].has_grams; }
  U32s gram_docs(size_t f, std::string_view gram) const;
  std::string source(uint32_t doc) const;
  uint64_t seq(uint32_t doc) const { return seq_base_ + seq_.get(doc); }
  const Bytes& file() const { return file_; }
  std::map<std::string, size_t> section_sizes() const;
  void verify() const;  // decodes everything; throws FormatError on any inconsistency
  // Appends live documents to d, remapping; returns new numbers (kNoDoc for dropped documents).
  U32s append_to(SegmentData& d, const std::vector<bool>& dead, const Config& cfg) const;

 private:
  struct FieldState {
    Fst fst;
    Span post, pos;
    PackedReader lengths;
    uint64_t total = 0;
    uint32_t with = 0;
    NumColumn num;
    KeyColumn key;
    Bkd bkd;
    std::shared_ptr<Hnsw> hnsw;
    U32s vec_docs;
    std::shared_ptr<FmIndex> fm;
    bool has_grams = false;
    Fst gram_fst;
    Span gram_lists;
    std::unordered_map<uint32_t, std::pair<double, double>> geo;
  };
  Span section(const std::string& n) const;
  bool has(const std::string& n) const { return sections_.count(n) > 0; }
  Bytes file_;
  std::map<std::string, Span> sections_;
  uint32_t docs_ = 0;
  std::vector<FieldDef> fields_;
  std::vector<FieldState> fields_data_;
  PackedReader seq_, src_off_;
  uint64_t seq_base_ = 0;
  Span src_;
  size_t src_blocks_ = 0;
};

std::set<std::string> text_trigrams(std::string_view text);

}  // namespace cc
