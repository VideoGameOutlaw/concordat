#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

#include "index/lz.hpp"
#include "index/segment.hpp"

namespace cc {

namespace {

void put_impacts(ByteWriter& w, const Impacts& im) {
  w.varint(im.size());
  for (auto& i : im) { w.varint(i.freq); w.varint(i.len); }
}

// List layout: df, cf, positions offset and length, impacts, then (with more than one block) the skip tables, then blocks.
void write_list(ByteWriter& w, ByteWriter& wp, const TermData& t, const U32s& lengths, bool has_pos) {
  size_t df = t.docs.size(), blocks = (df + kBlock - 1) / kBlock;
  auto len = [&](uint32_t d) { return d < lengths.size() ? lengths[d] : 1u; };
  ByteWriter body, imp, l_last, l_doc, l_pos, l_imp, l1, pos;
  Impacts whole;
  size_t p = 0;
  for (size_t b = 0; b < blocks; b++) {
    size_t lo = b * kBlock, hi = std::min(df, lo + kBlock);
    l_doc.u32(uint32_t(body.size()));
    l_pos.u32(uint32_t(pos.size()));
    l_imp.u32(uint32_t(imp.size()));
    l_last.u32(t.docs[hi - 1]);
    if (b % 8 == 7 || b + 1 == blocks) l1.u32(t.docs[hi - 1]);
    U32s d, f;
    Impacts im;
    for (size_t i = lo; i < hi; i++) {
      d.push_back(t.docs[i] - (i ? t.docs[i - 1] + 1 : 0));
      f.push_back(t.freqs[i] - 1);
      im.push_back({t.freqs[i], len(t.docs[i])});
      if (!has_pos) continue;
      uint32_t lp = 0, lb = 0;
      for (uint32_t k = 0; k < t.freqs[i]; k++) {
        const Pos& q = t.pos[p++];
        pos.varint(q.pos - lp);
        pos.varint(q.begin - lb);
        pos.varint(q.end - q.begin);
        lp = q.pos;
        lb = q.begin;
      }
    }
    encode_block(body, d);
    encode_block(body, f);
    whole.insert(whole.end(), im.begin(), im.end());
    put_impacts(imp, pareto(std::move(im)));
  }
  w.varint(df);
  w.varint(std::accumulate(t.freqs.begin(), t.freqs.end(), uint64_t(0)));
  w.varint(wp.size());
  w.varint(pos.size());
  put_impacts(w, pareto(std::move(whole)));
  if (blocks > 1) {
    w.raw(l_last.out);
    w.raw(l_doc.out);
    w.raw(l_pos.out);
    w.raw(l_imp.out);
    w.raw(l1.out);
    w.blob(imp.out);
  }
  w.blob(body.out);
  wp.raw(pos.out);
}

void write_numbers(ByteWriter& w, const std::map<uint32_t, double>& v, uint32_t docs) {
  std::vector<uint64_t> has(docs / 64 + 1, 0), vals(docs, 0);
  double lo = INFINITY, hi = -INFINITY;
  bool ints = true;
  for (auto& [d, x] : v) {
    has[d / 64] |= 1ull << (d % 64);
    lo = std::min(lo, x);
    hi = std::max(hi, x);
    ints &= x == std::floor(x) && std::fabs(x) < 0x1p52;
  }
  uint64_t g = 0;
  if (ints) {
    for (auto& [d, x] : v) g = std::gcd(g, uint64_t(x - lo));
    if (!g) g = 1;
  }
  uint64_t top = 0;
  for (auto& [d, x] : v) top = std::max(top, vals[d] = ints ? uint64_t(x - lo) / g : sortable(x));
  for (uint64_t h : has) w.u64(h);
  w.u8(ints);
  w.f64(ints ? lo : 0);
  w.f64(double(g));
  w.u8(uint8_t(bit_width64(top)));
  pack_bits(w, vals, bit_width64(top));
}

}  // namespace

Bytes write_segment(const SegmentData& d, const Config& cfg) {
  std::vector<std::pair<std::string, Bytes>> secs;
  auto put = [&](std::string n, ByteWriter& w) { secs.emplace_back(std::move(n), std::move(w.out)); };
  ByteWriter meta;
  meta.varint(d.docs);
  meta.varint(d.fields.size());
  for (size_t f = 0; f < d.fields.size(); f++) {
    meta.str(cfg.fields[f].name);
    meta.u8(uint8_t(cfg.fields[f].type));
    meta.varint(cfg.fields[f].dim);
  }
  put("meta", meta);
  for (size_t f = 0; f < d.fields.size(); f++) {
    const FieldData& fd = d.fields[f];
    FieldType type = cfg.fields[f].type;
    std::string suf = std::to_string(f);
    if (type == FieldType::Text || type == FieldType::Keyword) {
      FstBuilder fst;
      ByteWriter post, pos, tf;
      U32s lens = fd.lengths;
      if (type == FieldType::Text) lens.resize(d.docs, 0);
      for (auto& [term, td] : fd.terms) {
        fst.add(term, post.size());
        write_list(post, pos, td, lens, type == FieldType::Text);
      }
      fst.finish(tf);
      put("terms" + suf, tf);
      put("post" + suf, post);
      if (type == FieldType::Text) {
        put("pos" + suf, pos);
        ByteWriter l;
        std::vector<uint64_t> v(lens.begin(), lens.end());
        uint64_t top = v.empty() ? 0 : *std::max_element(v.begin(), v.end());
        l.u8(uint8_t(bit_width64(top)));
        pack_bits(l, v, bit_width64(top));
        put("len" + suf, l);
      } else {
        ByteWriter k;
        std::vector<std::vector<uint64_t>> per(d.docs);
        uint64_t ord = 0;
        k.varint(fd.terms.size());
        for (auto& [term, td] : fd.terms) {
          k.str(term);
          for (uint32_t x : td.docs) per[x].push_back(ord);
          ord++;
        }
        std::vector<uint64_t> starts{0}, ords;
        for (auto& p : per) {
          ords.insert(ords.end(), p.begin(), p.end());
          starts.push_back(ords.size());
        }
        k.varint(ords.size());
        int sb = bit_width64(ords.size()), ob = bit_width64(fd.terms.empty() ? 0 : fd.terms.size() - 1);
        pack_bits(k, starts, sb);
        pack_bits(k, ords, ob);
        put("key" + suf, k);
      }
      if (type == FieldType::Text && cfg.trigrams) {
        std::map<std::string, U32s> grams;
        for (auto& [doc, text] : fd.raw)
          for (auto& g : text_trigrams(text)) grams[g].push_back(doc);
        FstBuilder gf;
        ByteWriter gl, gw;
        for (auto& [g, docs] : grams) {
          gf.add(g, gl.size());
          ByteWriter one;
          PartitionedEF::encode(one, docs);
          gl.blob(one.out);
        }
        gf.finish(gw);
        put("gram" + suf, gw);
        put("glist" + suf, gl);
      }
      if (type == FieldType::Text && cfg.fm) {
        std::vector<std::string> texts(d.docs);
        for (auto& [doc, text] : fd.raw) texts[doc] = text;
        ByteWriter w;
        FmIndex::build(w, texts);
        put("fm" + suf, w);
      }
    } else if (type == FieldType::Number) {
      ByteWriter n, b;
      write_numbers(n, fd.numbers, d.docs);
      std::vector<BkdPoint> pts;
      for (auto& [doc, x] : fd.numbers) pts.push_back({{sortable(x), 0}, doc});
      Bkd::build(b, std::move(pts), 1);
      put("num" + suf, n);
      put("bkd" + suf, b);
    } else if (type == FieldType::Geo) {
      ByteWriter b;
      std::vector<BkdPoint> pts;
      for (auto& [doc, g] : fd.geo) pts.push_back({{geo_encode(g.first, 90), geo_encode(g.second, 180)}, doc});
      Bkd::build(b, std::move(pts), 2);
      put("bkd" + suf, b);
    } else {
      Hnsw h(cfg.fields[f].dim);
      ByteWriter w;
      w.varint(fd.vectors.size());
      for (auto& [doc, v] : fd.vectors) {
        h.add(v.data());
        w.varint(doc);
      }
      h.encode(w);
      put("vec" + suf, w);
    }
  }
  {
    ByteWriter w, body;
    std::vector<uint64_t> off;
    for (size_t i = 0; i < d.source.size(); i += 16) {
      off.push_back(body.size());
      std::string joined;
      ByteWriter lens;
      for (size_t k = i; k < std::min(d.source.size(), i + 16); k++) {
        body.varint(d.source[k].size());
        joined += d.source[k];
      }
      lz_compress(body, joined);
    }
    int bits = bit_width64(body.size());
    w.u8(uint8_t(bits));
    pack_bits(w, off, bits);
    w.raw(body.out);
    put("src", w);
    ByteWriter s;
    uint64_t base = d.seq.empty() ? 0 : *std::min_element(d.seq.begin(), d.seq.end()), top = 0;
    std::vector<uint64_t> rel;
    for (uint64_t q : d.seq) { rel.push_back(q - base); top = std::max(top, q - base); }
    s.varint(base);
    s.u8(uint8_t(bit_width64(top)));
    pack_bits(s, rel, bit_width64(top));
    put("seq", s);
  }
  ByteWriter out, foot;
  out.raw("CCSEG01\n", 8);
  foot.varint(secs.size());
  for (auto& [n, b] : secs) {
    foot.str(n);
    foot.varint(out.size());
    foot.varint(b.size());
    foot.u32(crc32c(b));
    out.raw(b);
  }
  uint32_t fl = uint32_t(foot.size());
  out.raw(foot.out);
  out.u32(crc32c(foot.out));
  out.u32(fl);
  out.raw("\nCCEND01", 8);
  return std::move(out.out);
}

}  // namespace cc
