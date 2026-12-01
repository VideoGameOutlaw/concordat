#include <algorithm>
#include <cmath>

#include "index/lz.hpp"
#include "index/segment.hpp"

namespace cc {

std::optional<double> NumColumn::get(uint32_t doc) const {
  if (!present || doc / 64 >= has.size() || !(has[doc / 64] >> (doc % 64) & 1)) return std::nullopt;
  uint64_t v = vals.get(doc);
  return raw ? unsortable(v) : base + step * double(v);
}

std::vector<uint32_t> KeyColumn::get(uint32_t doc) const {
  std::vector<uint32_t> o;
  if (!starts.count) return o;
  uint64_t a = starts.get(doc), b = starts.get(size_t(doc) + 1);
  for (; a < b; a++) {
    uint64_t v = ords.get(size_t(a));
    if (v >= dict.size()) throw FormatError("keyword ordinal");
    o.push_back(uint32_t(v));
  }
  return o;
}

Span Segment::section(const std::string& n) const {
  auto it = sections_.find(n);
  if (it == sections_.end()) throw FormatError("missing section " + n);
  return it->second;
}

int Segment::field(const std::string& name) const {
  for (size_t i = 0; i < fields_.size(); i++)
    if (fields_[i].name == name) return int(i);
  return -1;
}

Segment::Segment(Bytes file) : file_(std::move(file)) {
  Span all(file_);
  if (all.n < 24 || std::memcmp(all.p, "CCSEG01\n", 8) || std::memcmp(all.p + all.n - 8, "\nCCEND01", 8)) throw FormatError("not a segment file");
  ByteReader tail(all, all.n - 16);
  uint32_t fcrc = tail.u32(), flen = tail.u32();
  if (flen > all.n - 24) throw FormatError("footer length");
  Span foot = all.sub(all.n - 16 - flen, flen);
  if (crc32c(foot) != fcrc) throw FormatError("footer checksum");
  ByteReader r(foot);
  for (size_t n = r.count(7); n; n--) {
    std::string name = r.str();
    uint64_t off = r.varint(), len = r.varint();
    uint32_t crc = r.u32();
    if (off > all.n || len > all.n) throw FormatError("section bounds");
    Span s = all.sub(size_t(off), size_t(len));
    if (crc32c(s) != crc) throw FormatError("checksum of section " + name);
    sections_[name] = s;
  }
  ByteReader m(section("meta"));
  docs_ = m.varint32();
  if (docs_ > file_.size() * 8 || docs_ == kNoDoc) throw FormatError("document count");
  size_t nf = m.count(3);
  for (size_t i = 0; i < nf; i++) {
    FieldDef f;
    f.name = m.str();
    uint8_t t = m.u8();
    if (t > 4) throw FormatError("field type");
    f.type = FieldType(t);
    f.dim = m.varint32();
    fields_.push_back(f);
  }
  fields_data_.resize(nf);
  for (size_t i = 0; i < nf; i++) {
    FieldState& s = fields_data_[i];
    std::string suf = std::to_string(i);
    switch (fields_[i].type) {
      case FieldType::Text: {
        s.fst = Fst(section("terms" + suf));
        s.post = section("post" + suf);
        s.pos = section("pos" + suf);
        ByteReader l(section("len" + suf));
        int bits = l.u8();
        s.lengths = PackedReader(l.take(l.left()), bits, docs_);
        for (uint32_t d = 0; d < docs_; d++) {
          uint64_t x = s.lengths.get(d);
          s.total += x;
          s.with += x > 0;
        }
        if (has("gram" + suf)) {
          s.has_grams = true;
          s.gram_fst = Fst(section("gram" + suf));
          s.gram_lists = section("glist" + suf);
        }
        if (has("fm" + suf)) s.fm = std::make_shared<FmIndex>(section("fm" + suf));
        break;
      }
      case FieldType::Keyword: {
        s.fst = Fst(section("terms" + suf));
        s.post = section("post" + suf);
        ByteReader k(section("key" + suf));
        size_t n = k.count();
        for (size_t t = 0; t < n; t++) s.key.dict.push_back(k.str());
        uint64_t ords = k.varint();
        if (ords > file_.size() * 8) throw FormatError("ordinal count");
        int sb = bit_width64(ords), ob = bit_width64(n ? n - 1 : 0);
        s.key.starts = PackedReader(k.take(PackedReader::bytes(size_t(docs_) + 1, sb)), sb, size_t(docs_) + 1);
        s.key.ords = PackedReader(k.take(PackedReader::bytes(size_t(ords), ob)), ob, size_t(ords));
        for (uint32_t d = 0; d < docs_; d++) s.with += s.key.starts.get(d + 1) > s.key.starts.get(d);
        s.total = ords;
        break;
      }
      case FieldType::Number: {
        ByteReader n(section("num" + suf));
        s.num.present = true;
        for (size_t w = 0; w < docs_ / 64 + 1; w++) s.num.has.push_back(n.u64());
        s.num.raw = !n.u8();
        s.num.base = n.f64();
        s.num.step = n.f64();
        int bits = n.u8();
        s.num.vals = PackedReader(n.take(n.left()), bits, docs_);
        s.bkd = Bkd(section("bkd" + suf));
        break;
      }
      case FieldType::Geo:
        s.bkd = Bkd(section("bkd" + suf));
        s.bkd.all([&](const BkdPoint& p) {
          if (p.doc >= docs_) throw FormatError("geo document");
          s.geo[p.doc] = {geo_decode(uint32_t(p.v[0]), 90), geo_decode(uint32_t(p.v[1]), 180)};
        });
        break;
      case FieldType::Vector: {
        ByteReader v(section("vec" + suf));
        size_t n = v.count();
        for (size_t k = 0; k < n; k++) {
          s.vec_docs.push_back(v.varint32());
          if (s.vec_docs.back() >= docs_) throw FormatError("vector document");
        }
        s.hnsw = std::make_shared<Hnsw>(Hnsw::decode(v));
        if (s.hnsw->size() != n || s.hnsw->dim() != fields_[i].dim) throw FormatError("vector count");
        break;
      }
    }
  }
  ByteReader s(section("src"));
  src_blocks_ = (size_t(docs_) + 15) / 16;
  int bits = s.u8();
  src_off_ = PackedReader(s.take(PackedReader::bytes(src_blocks_, bits)), bits, src_blocks_);
  src_ = s.take(s.left());
  ByteReader q(section("seq"));
  seq_base_ = q.varint();
  int qb = q.u8();
  seq_ = PackedReader(q.take(q.left()), qb, docs_);
}

std::optional<Postings> Segment::postings(size_t f, std::string_view term) const {
  if (f >= fields_data_.size()) return std::nullopt;
  auto off = fields_data_[f].fst.get(term);
  if (!off) return std::nullopt;
  return postings_at(f, *off);
}

Postings Segment::postings_at(size_t f, uint64_t off) const {
  return Postings(fields_data_[f].post, fields_data_[f].pos, size_t(off), docs_, fields_[f].type == FieldType::Text);
}

std::optional<std::pair<double, double>> Segment::geo(size_t f, uint32_t doc) const {
  auto it = fields_data_[f].geo.find(doc);
  if (it == fields_data_[f].geo.end()) return std::nullopt;
  return it->second;
}

U32s Segment::gram_docs(size_t f, std::string_view gram) const {
  U32s o;
  auto off = fields_data_[f].gram_fst.get(gram);
  if (!off) return o;
  ByteReader r(fields_data_[f].gram_lists, size_t(*off));
  PartitionedEF(r.blob()).decode(o);
  for (uint32_t d : o) if (d >= docs_) throw FormatError("trigram document");
  return o;
}

std::string Segment::source(uint32_t doc) const {
  if (doc >= docs_) throw FormatError("document number");
  ByteReader r(src_, size_t(src_off_.get(doc / 16)));
  size_t n = std::min<size_t>(16, docs_ - doc / 16 * 16), start = 0, len = 0, total = 0;
  for (size_t i = 0; i < n; i++) {
    uint64_t l = r.varint();
    if (l > (1u << 30)) throw FormatError("stored length");
    if (i == doc % 16) { start = total; len = size_t(l); }
    total += size_t(l);
  }
  std::string s = lz_decompress(r, total);
  if (s.size() != total) throw FormatError("stored block");
  return s.substr(start, len);
}

std::map<std::string, size_t> Segment::section_sizes() const {
  std::map<std::string, size_t> o;
  for (auto& [n, s] : sections_) o[n] = s.n;
  return o;
}

void Segment::verify() const {
  for (size_t f = 0; f < fields_.size(); f++) {
    auto& s = fields_data_[f];
    bool text = fields_[f].type == FieldType::Text;
    if (text || fields_[f].type == FieldType::Keyword) {
      uint64_t total = 0;
      s.fst.each([&](const std::string& t, uint64_t off) {
        Postings p = postings_at(f, off);
        uint64_t n = 0, cf = 0;
        uint32_t prev = kNoDoc;
        for (uint32_t d = p.next(); d != kNoDoc; d = p.next()) {
          if (prev != kNoDoc && d <= prev) throw FormatError("postings of \"" + t + "\" are out of order");
          prev = d;
          n++;
          cf += p.freq();
          if (text) {
            size_t k;
            const Pos* q = p.positions(k);
            for (size_t i = 1; i < k; i++) if (q[i].pos <= q[i - 1].pos) throw FormatError("positions of \"" + t + "\"");
            bool dom = false;
            for (auto& im : p.impacts) dom |= im.freq >= p.freq() && im.len <= length(f, d);
            if (!dom) throw FormatError("impacts of \"" + t + "\"");
          }
        }
        if (n != p.df || cf != p.cf) throw FormatError("counts of \"" + t + "\"");
        total += cf;
        return true;
      });
      if (total != s.total) throw FormatError("total length of field " + fields_[f].name);
      if (s.has_grams)
        s.gram_fst.each([&](const std::string& g, uint64_t) { gram_docs(f, g); return true; });
      if (s.fm) for (uint32_t d = 0; d < docs_; d++) s.fm->extract(d);
      for (uint32_t d = 0; !text && d < docs_; d++) s.key.get(d);
    }
    if (fields_[f].type == FieldType::Number) {
      size_t n = 0, m = 0;
      s.bkd.all([&](const BkdPoint& p) {
        n++;
        auto v = p.doc < docs_ ? s.num.get(p.doc) : std::nullopt;
        if (!v || sortable(*v) != p.v[0]) throw FormatError("column and tree disagree in field " + fields_[f].name);
      });
      for (uint32_t d = 0; d < docs_; d++) m += s.num.get(d).has_value();
      if (n != m) throw FormatError("column and tree disagree in field " + fields_[f].name);
    }
  }
  for (uint32_t d = 0; d < docs_; d++) {
    Json j = Json::parse(source(d));
    const Json* id = j.get("id");
    if (!id) throw FormatError("stored document without id");
    auto p = postings(0, id->str);
    if (!p || p->advance(d) != d) throw FormatError("id term of document " + std::to_string(d));
    seq(d);
  }
}

U32s Segment::append_to(SegmentData& o, const std::vector<bool>& dead, const Config& cfg) const {
  U32s map(docs_, kNoDoc);
  uint32_t base = o.docs;
  for (uint32_t d = 0; d < docs_; d++) {
    if (dead[d]) continue;
    map[d] = o.docs++;
    o.source.push_back(source(d));
    o.seq.push_back(seq(d));
  }
  if (o.fields.size() < fields_.size()) o.fields.resize(fields_.size());
  for (size_t f = 0; f < fields_.size(); f++) {
    if (cfg.fields[f].name != fields_[f].name) throw FormatError("field numbering");
    auto& s = fields_data_[f];
    FieldData& fd = o.fields[f];
    bool text = fields_[f].type == FieldType::Text;
    if (text || fields_[f].type == FieldType::Keyword) {
      if (text) {
        fd.lengths.resize(base, 0);
        for (uint32_t d = 0; d < docs_; d++) if (map[d] != kNoDoc) fd.lengths.push_back(length(f, d));
      }
      s.fst.each([&](const std::string& t, uint64_t off) {
        Postings p = postings_at(f, off);
        TermData* td = nullptr;
        for (uint32_t d = p.next(); d != kNoDoc; d = p.next()) {
          if (map[d] == kNoDoc) continue;
          if (!td) td = &fd.terms[t];
          td->docs.push_back(map[d]);
          td->freqs.push_back(p.freq());
          if (text) {
            size_t n;
            const Pos* q = p.positions(n);
            td->pos.insert(td->pos.end(), q, q + n);
          }
        }
        return true;
      });
      if (text && (cfg.trigrams || cfg.fm))
        for (uint32_t d = 0; d < docs_; d++)
          if (map[d] != kNoDoc) {
            Json j = Json::parse(o.source[map[d]]);
            if (const Json* v = j.get(fields_[f].name)) fd.raw[map[d]] = v->str;
          }
    }
    if (fields_[f].type == FieldType::Number)
      for (uint32_t d = 0; d < docs_; d++)
        if (map[d] != kNoDoc) if (auto v = s.num.get(d)) fd.numbers[map[d]] = *v;
    if (fields_[f].type == FieldType::Geo)
      for (auto& [d, g] : s.geo) if (map[d] != kNoDoc) fd.geo[map[d]] = g;
    if (fields_[f].type == FieldType::Vector)
      for (size_t i = 0; i < s.vec_docs.size(); i++)
        if (uint32_t nd = map[s.vec_docs[i]]; nd != kNoDoc) fd.vectors[nd] = {s.hnsw->vec(i), s.hnsw->vec(i) + s.hnsw->dim()};
  }
  return map;
}

}  // namespace cc
