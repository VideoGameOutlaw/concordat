#include <algorithm>

#include "index/segment.hpp"

namespace cc {

namespace {
Impacts get_impacts(ByteReader& r) {
  size_t n = r.count(2);
  Impacts im;
  for (size_t i = 0; i < n; i++) {
    uint32_t f = r.varint32();
    im.push_back({f, r.varint32()});
  }
  return im;
}
}  // namespace

Postings::Postings(Span list, Span positions, size_t at, uint32_t max_doc, bool has_pos) : has_pos_(has_pos), max_doc_(max_doc) {
  ByteReader r(list, at);
  df = r.varint32();
  if (df > max_doc) throw FormatError("document frequency");
  cf = r.varint();
  uint64_t po = r.varint(), pl = r.varint();
  if (has_pos) pos_ = positions.sub(size_t(po), size_t(pl));
  impacts = get_impacts(r);
  blocks_ = (df + kBlock - 1) / kBlock;
  if (blocks_ > 1) {
    t_last_ = r.take(blocks_ * 4);
    t_doc_ = r.take(blocks_ * 4);
    t_pos_ = r.take(blocks_ * 4);
    t_imp_ = r.take(blocks_ * 4);
    l1_ = r.take((blocks_ + 7) / 8 * 4);
    imp_ = r.blob();
  }
  docs_ = r.blob();
}

uint32_t Postings::last(size_t b) const {
  return blocks_ == 1 ? kNoDoc - 1 : load32(t_last_, b);
}

// First block at or after `from` whose last document is >= target: gallop over the upper level, then scan eight.
size_t Postings::seek(size_t from, uint32_t target) const {
  if (blocks_ <= 1) return from;
  if (from >= blocks_ || last(from) >= target) return from;
  size_t g = from / 8, groups = (blocks_ + 7) / 8, step = 1;
  if (load32(l1_, g) < target) {
    size_t lo = g;  // l1[lo] < target
    while (lo + step < groups && load32(l1_, lo + step) < target) { lo += step; step *= 2; }
    size_t hi = std::min(groups, lo + step);
    while (lo + 1 < hi) {
      size_t m = (lo + hi) / 2;
      if (load32(l1_, m) < target) lo = m; else hi = m;
    }
    g = hi;
    if (g == groups) return blocks_;
    from = g * 8;
  }
  while (from < blocks_ && last(from) < target) from++;
  return from;
}

void Postings::load(size_t b) {
  size_t off = blocks_ == 1 ? 0 : load32(t_doc_, b);
  ByteReader r(docs_, off);
  size_t n = std::min(kBlock, size_t(df) - b * kBlock);
  decode_block(r, n, block_docs_);
  uint64_t d = b ? uint64_t(last(b - 1)) + 1 : 0;
  for (auto& x : block_docs_) {
    d += x;
    if (d >= max_doc_) throw FormatError("posting outside its segment");
    x = uint32_t(d++);
  }
  freq_pos_ = r.pos();
  freqs_ready_ = false;
  pos_at_ = SIZE_MAX;
  block_ = b;
  blocks_decoded++;
}

void Postings::load_freqs() {
  if (freqs_ready_) return;
  ByteReader r(docs_, freq_pos_);
  decode_block(r, block_docs_.size(), freqs_);
  for (auto& f : freqs_) {
    if (f == UINT32_MAX) throw FormatError("frequency");
    f++;
  }
  freqs_ready_ = true;
}

uint32_t Postings::next() {
  if (block_ == SIZE_MAX) {
    if (!blocks_) return doc_ = kNoDoc;
    load(0);
    at_ = 0;
    return doc_ = block_docs_[0];
  }
  if (block_ >= blocks_) return doc_ = kNoDoc;
  if (++at_ < block_docs_.size()) return doc_ = block_docs_[at_];
  if (block_ + 1 >= blocks_) { block_ = blocks_; return doc_ = kNoDoc; }
  load(block_ + 1);
  at_ = 0;
  return doc_ = block_docs_[0];
}

uint32_t Postings::advance(uint32_t target) {
  if (!blocks_ || (block_ != SIZE_MAX && block_ >= blocks_)) return doc_ = kNoDoc;
  size_t from = block_ == SIZE_MAX ? 0 : block_;
  size_t b = seek(from, target);
  if (b >= blocks_) { block_ = blocks_; return doc_ = kNoDoc; }
  if (b != block_) { load(b); at_ = 0; }
  // Gallop inside the block.
  size_t step = 1, lo = at_, n = block_docs_.size();
  if (block_docs_[lo] >= target) return doc_ = block_docs_[lo];
  while (lo + step < n && block_docs_[lo + step] < target) { lo += step; step *= 2; }
  auto it = std::lower_bound(block_docs_.begin() + std::ptrdiff_t(lo), block_docs_.begin() + std::ptrdiff_t(std::min(n, lo + step + 1)), target);
  at_ = size_t(it - block_docs_.begin());
  if (at_ < n) return doc_ = block_docs_[at_];
  block_ = blocks_;  // only possible in the last block
  return doc_ = kNoDoc;
}

void Postings::shallow(uint32_t target) {
  if (block_ != SIZE_MAX && sblock_ < block_) sblock_ = block_;
  sblock_ = seek(sblock_, target);
}

const Impacts& Postings::block_impacts() {
  if (blocks_ <= 1 || sblock_ >= blocks_) return impacts;
  if (cur_imp_block_ != sblock_) {
    ByteReader r(imp_, load32(t_imp_, sblock_));
    cur_imp_ = get_impacts(r);
    cur_imp_block_ = sblock_;
  }
  return cur_imp_;
}

const Pos* Postings::positions(size_t& n) {
  load_freqs();
  if (!has_pos_) throw FormatError("field has no positions");
  if (pos_at_ != block_) {
    ByteReader r(pos_, blocks_ == 1 ? 0 : load32(t_pos_, block_));
    block_pos_.clear();
    pos_start_.clear();
    for (uint32_t f : freqs_) {
      pos_start_.push_back(block_pos_.size());
      uint32_t p = 0, b = 0;
      if (f > r.left()) throw FormatError("positions truncated");
      for (uint32_t k = 0; k < f; k++) {
        p += r.varint32();
        b += r.varint32();
        block_pos_.push_back({p, b, b + r.varint32()});
      }
    }
    pos_at_ = block_;
  }
  n = freqs_[at_];
  return block_pos_.data() + pos_start_[at_];
}

}  // namespace cc
