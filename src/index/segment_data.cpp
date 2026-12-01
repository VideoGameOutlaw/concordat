#include <algorithm>
#include <cmath>

#include "index/segment.hpp"
#include "text/unicode.hpp"

namespace cc {

const char* type_name(FieldType t) {
  switch (t) {
    case FieldType::Text: return "text";
    case FieldType::Keyword: return "keyword";
    case FieldType::Number: return "number";
    case FieldType::Geo: return "geo";
    case FieldType::Vector: return "vector";
  }
  return "?";
}

int Config::field(const std::string& name) const {
  for (size_t i = 0; i < fields.size(); i++)
    if (fields[i].name == name) return int(i);
  return -1;
}

void Config::encode(ByteWriter& w) const {
  w.u8(uint8_t(analyzer.stem));
  w.u8(uint8_t(analyzer.stop | analyzer.accents << 1 | trigrams << 2 | fm << 3));
  w.varint(keyword_fields.size());
  for (auto& k : keyword_fields) w.str(k);
  w.varint(fields.size());
  for (auto& f : fields) {
    w.str(f.name);
    w.u8(uint8_t(f.type));
    w.varint(f.dim);
  }
}

Config Config::decode(ByteReader& r) {
  Config c;
  uint8_t s = r.u8(), b = r.u8();
  if (s > 2 || b > 15) throw FormatError("configuration");
  c.analyzer.stem = AnalyzerConfig::Stem(s);
  c.analyzer.stop = b & 1;
  c.analyzer.accents = b & 2;
  c.trigrams = b & 4;
  c.fm = b & 8;
  for (size_t n = r.count(); n; n--) c.keyword_fields.push_back(r.str());
  for (size_t n = r.count(3); n; n--) {
    FieldDef f;
    f.name = r.str();
    uint8_t t = r.u8();
    if (t > 4) throw FormatError("field type");
    f.type = FieldType(t);
    f.dim = r.varint32();
    c.fields.push_back(f);
  }
  return c;
}

std::set<std::string> text_trigrams(std::string_view text) {
  auto g = char_ngrams(text, 3);
  return {g.begin(), g.end()};
}

namespace {

struct Parsed {
  std::string name;
  FieldType type;
  const Json* v;
  uint32_t dim = 0;
};

Parsed classify_value(const std::string& name, const Json& v, const Config& cfg) {
  auto bad = [&](const std::string& m) -> IndexError { return IndexError("field \"" + name + "\": " + m); };
  bool key = name == "id" || name == "parent" ||
             std::find(cfg.keyword_fields.begin(), cfg.keyword_fields.end(), name) != cfg.keyword_fields.end();
  if (name.empty()) throw IndexError("empty field name");
  for (char c : name)
    if (!(std::isalnum(uint8_t(c)) || c == '_' || c == '-' || c == '.')) throw bad("names may use letters, digits, '_', '-' and '.'");
  switch (v.kind) {
    case Json::Str:
      if (utf8_error(v.str) != std::string::npos) throw bad("text is not valid UTF-8");
      if (v.str.find('\0') != std::string::npos) throw bad("text contains a NUL character");
      return {name, key ? FieldType::Keyword : FieldType::Text, &v};
    case Json::Bool: return {name, FieldType::Keyword, &v};
    case Json::Num:
      if (key) throw bad("a keyword field needs strings");
      return {name, FieldType::Number, &v};
    case Json::Arr: {
      if (v.arr.empty()) throw bad("empty arrays are not supported");
      bool str = true, num = true;
      for (auto& x : v.arr) { str &= x.kind == Json::Str; num &= x.kind == Json::Num; }
      if (str) {
        for (auto& x : v.arr) if (utf8_error(x.str) != std::string::npos) throw bad("text is not valid UTF-8");
        return {name, FieldType::Keyword, &v};
      }
      if (num && !key) return {name, FieldType::Vector, &v, uint32_t(v.arr.size())};
      throw bad("arrays must hold only strings or only numbers");
    }
    case Json::Obj: {
      const Json *lat = v.get("lat"), *lon = v.get("lon");
      if (!lat || !lon || lat->kind != Json::Num || lon->kind != Json::Num || v.obj.size() != 2) throw bad("objects must be {\"lat\":..,\"lon\":..}");
      if (std::fabs(lat->num) > 90 || std::fabs(lon->num) > 180) throw bad("coordinates out of range");
      return {name, FieldType::Geo, &v};
    }
    case Json::Null: break;
  }
  throw bad("null is not supported");
}

}  // namespace

uint32_t SegmentData::add(const Json& doc, uint64_t seqno, Config& cfg, const Analyzer& an) {
  if (doc.kind != Json::Obj) throw IndexError("a document must be a JSON object");
  const Json* id = doc.get("id");
  if (!id || id->kind != Json::Str || id->str.empty() || id->str.size() > 255) throw IndexError("a document needs a string \"id\" of 1 to 255 bytes");
  std::vector<Parsed> ps;
  for (auto& [k, v] : doc.obj) {
    if (v.kind == Json::Null) continue;
    Parsed p = classify_value(k, v, cfg);
    for (auto& q : ps) if (q.name == k) throw IndexError("field \"" + k + "\" appears twice");
    int f = cfg.field(k);
    if (f >= 0) {
      auto& d = cfg.fields[size_t(f)];
      if (d.type != p.type) throw IndexError("field \"" + k + "\" is " + type_name(d.type) + " but this document gives " + type_name(p.type));
      if (d.type == FieldType::Vector && d.dim != p.dim) throw IndexError("field \"" + k + "\" has dimension " + std::to_string(d.dim) + ", not " + std::to_string(p.dim));
    }
    ps.push_back(p);
  }
  uint32_t n = docs++;
  for (auto& p : ps) {
    if (cfg.field(p.name) < 0) cfg.fields.push_back({p.name, p.type, p.dim});
    size_t f = size_t(cfg.field(p.name));
    if (fields.size() <= f) fields.resize(f + 1);
    FieldData& fd = fields[f];
    switch (p.type) {
      case FieldType::Text: {
        auto toks = an.analyze(p.v->str);
        fd.lengths.resize(n, 0);
        fd.lengths.push_back(uint32_t(toks.size()));
        for (auto& t : toks) {
          TermData& td = fd.terms[t.term];
          if (td.docs.empty() || td.docs.back() != n) { td.docs.push_back(n); td.freqs.push_back(0); bytes += 48; }
          td.freqs.back()++;
          td.pos.push_back({t.pos, t.begin, t.end});
          bytes += 12;
        }
        if (cfg.trigrams || cfg.fm) fd.raw[n] = p.v->str;
        break;
      }
      case FieldType::Keyword: {
        std::set<std::string> vals;
        if (p.v->kind == Json::Str) vals.insert(p.v->str);
        else if (p.v->kind == Json::Bool) vals.insert(p.v->b ? "true" : "false");
        else for (auto& x : p.v->arr) vals.insert(x.str);
        for (auto s : vals) {
          if (s.size() > 255) s.resize(255);
          TermData& td = fd.terms[s];
          if (!td.docs.empty() && td.docs.back() == n) continue;
          td.docs.push_back(n);
          td.freqs.push_back(1);
          bytes += 32;
        }
        break;
      }
      case FieldType::Number: fd.numbers[n] = p.v->num; bytes += 48; break;
      case FieldType::Geo: fd.geo[n] = {p.v->get("lat")->num, p.v->get("lon")->num}; bytes += 64; break;
      case FieldType::Vector: {
        std::vector<float> v;
        for (auto& x : p.v->arr) v.push_back(float(x.num));
        bytes += v.size() * 4;
        fd.vectors[n] = std::move(v);
        break;
      }
    }
  }
  source.push_back(doc.dump());
  bytes += source.back().size();
  seq.push_back(seqno);
  return n;
}

Impacts pareto(Impacts a, size_t cap) {
  std::sort(a.begin(), a.end(), [](auto& x, auto& y) { return x.len != y.len ? x.len < y.len : x.freq > y.freq; });
  Impacts o;
  for (auto& x : a)
    if (o.empty() || x.freq > o.back().freq) {
      if (!o.empty() && o.back().len == x.len) continue;
      o.push_back(x);
    }
  // Too many: merge neighbours into (max freq, min len), which still dominates both.
  while (o.size() > cap) {
    Impacts m;
    for (size_t i = 0; i < o.size(); i += 2) m.push_back(i + 1 < o.size() ? Impact{o[i + 1].freq, o[i].len} : o[i]);
    o = m;
  }
  return o;
}

}  // namespace cc
