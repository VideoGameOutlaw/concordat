#include "succinct/fm.hpp"

#include <algorithm>
#include <bit>

namespace cc {

namespace {

// SA-IS on an integer string ending in a unique smallest 0.
void sais(const std::vector<int32_t>& s, std::vector<int32_t>& sa, int32_t k) {
  int32_t n = int32_t(s.size());
  sa.assign(s.size(), -1);
  if (n == 1) { sa[0] = 0; return; }
  std::vector<bool> stype(s.size(), false);
  stype[size_t(n) - 1] = true;
  for (int32_t i = n - 2; i >= 0; i--)
    stype[size_t(i)] = s[size_t(i)] < s[size_t(i) + 1] || (s[size_t(i)] == s[size_t(i) + 1] && stype[size_t(i) + 1]);
  auto lms = [&](int32_t i) { return i > 0 && stype[size_t(i)] && !stype[size_t(i) - 1]; };
  std::vector<int32_t> size(size_t(k), 0), b(size_t(k), 0);
  for (int32_t c : s) size[size_t(c)]++;
  auto tails = [&] { int32_t t = 0; for (size_t c = 0; c < size_t(k); c++) b[c] = (t += size[c]); };
  auto heads = [&] { int32_t t = 0; for (size_t c = 0; c < size_t(k); c++) { b[c] = t; t += size[c]; } };
  auto induce = [&](const std::vector<int32_t>& order) {
    std::fill(sa.begin(), sa.end(), -1);
    tails();
    for (size_t i = order.size(); i-- > 0;) sa[size_t(--b[size_t(s[size_t(order[i])])])] = order[i];
    heads();
    for (int32_t i = 0; i < n; i++) {
      int32_t j = sa[size_t(i)] - 1;
      if (j >= 0 && !stype[size_t(j)]) sa[size_t(b[size_t(s[size_t(j)])]++)] = j;
    }
    tails();
    for (int32_t i = n - 1; i >= 0; i--) {
      int32_t j = sa[size_t(i)] - 1;
      if (j >= 0 && stype[size_t(j)]) sa[size_t(--b[size_t(s[size_t(j)])])] = j;
    }
  };
  std::vector<int32_t> l;
  for (int32_t i = 0; i < n; i++) if (lms(i)) l.push_back(i);
  induce(l);
  std::vector<int32_t> sorted, name(s.size(), -1);
  for (int32_t x : sa) if (lms(x)) sorted.push_back(x);
  int32_t names = 0, prev = -1;
  for (int32_t x : sorted) {
    bool same = prev >= 0;
    for (int32_t d = 0; same; d++) {
      bool ex = d > 0 && lms(x + d), ep = d > 0 && lms(prev + d);
      if (x + d >= n || prev + d >= n || s[size_t(x + d)] != s[size_t(prev + d)] || ex != ep) same = false;
      else if (ex && ep) break;
    }
    if (!same) names++;
    name[size_t(x)] = names - 1;
    prev = x;
  }
  std::vector<int32_t> order;
  if (names == int32_t(sorted.size())) {
    order = sorted;
  } else {
    std::vector<int32_t> r, rsa;
    for (int32_t x : l) r.push_back(name[size_t(x)]);
    sais(r, rsa, names);
    for (int32_t x : rsa) order.push_back(l[size_t(x)]);
  }
  induce(order);
}

}  // namespace

std::vector<int32_t> suffix_array(std::string_view s) {
  std::vector<int32_t> t, sa;
  for (char c : s) t.push_back(int32_t(uint8_t(c)) + 1);
  t.push_back(0);
  sais(t, sa, 257);
  sa.erase(sa.begin());
  return sa;
}

std::vector<int32_t> lcp_array(std::string_view s, const std::vector<int32_t>& sa) {
  std::vector<int32_t> rank(sa.size()), lcp(sa.size(), 0);
  for (size_t i = 0; i < sa.size(); i++) rank[size_t(sa[i])] = int32_t(i);
  size_t h = 0;
  for (size_t i = 0; i < sa.size(); i++) {
    if (rank[i] == 0) { h = 0; continue; }
    size_t j = size_t(sa[size_t(rank[i]) - 1]);
    while (i + h < s.size() && j + h < s.size() && s[i + h] == s[j + h]) h++;
    lcp[size_t(rank[i])] = int32_t(h);
    if (h) h--;
  }
  return lcp;
}

void RankBits::index() {
  cum_.assign(w_.size() + 1, 0);
  for (size_t i = 0; i < w_.size(); i++) cum_[i + 1] = cum_[i] + uint32_t(std::popcount(w_[i]));
}

size_t RankBits::rank1(size_t i) const {
  size_t r = cum_[i / 64];
  if (i % 64) r += size_t(std::popcount(w_[i / 64] & ((1ull << (i % 64)) - 1)));
  return r;
}

void RankBits::encode(ByteWriter& w) const {
  w.varint(n_);
  for (uint64_t x : w_) w.u64(x);
}

RankBits RankBits::decode(ByteReader& r) {
  RankBits b;
  uint64_t n = r.varint();
  if (n / 64 + 1 > r.left() / 8) throw FormatError("bit vector length");
  b.assign(size_t(n));
  for (auto& x : b.w_) x = r.u64();
  if (n % 64 && b.w_.back() >> (n % 64)) throw FormatError("bit vector tail");
  if (n % 64 == 0 && b.w_.back()) throw FormatError("bit vector tail");
  b.index();
  return b;
}

void WaveletMatrix::build(std::string_view s) {
  std::string cur(s), nx;
  for (int l = 0; l < 8; l++) {
    bit_[l].assign(cur.size());
    nx.clear();
    std::string ones;
    for (size_t i = 0; i < cur.size(); i++) {
      if (uint8_t(cur[i]) >> (7 - l) & 1) { bit_[l].set(i); ones += cur[i]; } else nx += cur[i];
    }
    bit_[l].index();
    zeros_[l] = nx.size();
    cur = nx + ones;
  }
}

uint8_t WaveletMatrix::access(size_t i) const {
  unsigned v = 0;
  for (int l = 0; l < 8; l++) {
    bool b = bit_[l].get(i);
    v = v << 1 | unsigned(b);
    size_t r = bit_[l].rank1(i);
    i = b ? zeros_[l] + r : i - r;
  }
  return uint8_t(v);
}

size_t WaveletMatrix::rank(uint8_t c, size_t i) const {
  size_t lo = 0;
  for (int l = 0; l < 8; l++) {
    size_t a = bit_[l].rank1(lo), b = bit_[l].rank1(i);
    if (c >> (7 - l) & 1) { lo = zeros_[l] + a; i = zeros_[l] + b; } else { lo -= a; i -= b; }
  }
  return i - lo;
}

uint8_t WaveletMatrix::quantile(size_t lo, size_t hi, size_t k) const {
  unsigned v = 0;
  for (int l = 0; l < 8; l++) {
    size_t a = bit_[l].rank1(lo), b = bit_[l].rank1(hi), z = (hi - lo) - (b - a);
    v <<= 1;
    if (k < z) { lo -= a; hi -= b; } else { k -= z; v |= 1; lo = zeros_[l] + a; hi = zeros_[l] + b; }
  }
  return uint8_t(v);
}

void WaveletMatrix::encode(ByteWriter& w) const {
  for (auto& b : bit_) b.encode(w);
}

WaveletMatrix WaveletMatrix::decode(ByteReader& r, size_t n) {
  WaveletMatrix m;
  for (int l = 0; l < 8; l++) {
    m.bit_[l] = RankBits::decode(r);
    if (m.bit_[l].size() != n) throw FormatError("wavelet level length");
    m.zeros_[l] = n - m.bit_[l].rank1(n);
  }
  return m;
}

void FmIndex::build(ByteWriter& w, const std::vector<std::string>& docs, size_t sample) {
  std::string t;
  U32s starts;
  for (auto& d : docs) {
    starts.push_back(uint32_t(t.size()));
    for (char c : d) t += c ? c : ' ';  // NUL separates documents
    t += '\0';
  }
  auto sa = suffix_array(t);
  size_t n = t.size();
  std::string bwt(n, '\0');
  RankBits mark;
  mark.assign(n);
  std::vector<uint64_t> samples, rows(docs.size());
  for (size_t i = 0; i < n; i++) {
    size_t p = size_t(sa[i]);
    bwt[i] = p ? t[p - 1] : t[n - 1];
    auto it = std::lower_bound(starts.begin(), starts.end(), uint32_t(p));
    bool start = it != starts.end() && *it == p;
    if (t[p] == '\0') {  // the separator that ends a document: extraction starts here
      auto after = std::upper_bound(starts.begin(), starts.end(), uint32_t(p));
      rows[size_t(after - starts.begin()) - 1] = i;
    }
    if (p % sample == 0 || start) { mark.set(i); samples.push_back(p); }
  }
  WaveletMatrix wm;
  wm.build(bwt);
  w.varint(n);
  w.varint(docs.size());
  w.varint(sample);
  wm.encode(w);
  mark.encode(w);
  int bits = bit_width64(n);
  w.varint(samples.size());
  pack_bits(w, samples, bits);
  pack_bits(w, rows, bits);
  ByteWriter ef;
  EliasFano::encode(ef, starts, uint32_t(n) + 1);
  w.blob(ef.out);
}

FmIndex::FmIndex(Span s) {
  ByteReader r(s);
  n_ = r.varint32();
  size_t docs = size_t(r.varint());
  if (docs > n_) throw FormatError("fm document count");
  sample_ = size_t(r.varint());
  if (!sample_) throw FormatError("fm sample rate");
  wm_ = WaveletMatrix::decode(r, n_);
  marked_ = RankBits::decode(r);
  if (marked_.size() != n_) throw FormatError("fm marks");
  int bits = bit_width64(n_);
  size_t k = size_t(r.varint());
  if (k != marked_.rank1(n_)) throw FormatError("fm samples");
  sa_ = PackedReader(r.take(PackedReader::bytes(k, bits)), bits, k);
  end_row_ = PackedReader(r.take(PackedReader::bytes(docs, bits)), bits, docs);
  starts_.open(r.blob());
  if (starts_.size() != docs) throw FormatError("fm starts");
  starts_.decode(doc_start_);
  c_.assign(257, 0);
  for (int c = 0; c < 256; c++) c_[size_t(c) + 1] = c_[size_t(c)] + wm_.rank(uint8_t(c), n_);
}

std::pair<size_t, size_t> FmIndex::range(std::string_view pat) const {
  size_t lo = 0, hi = n_;
  for (size_t i = pat.size(); i-- > 0 && lo < hi;) {
    uint8_t c = uint8_t(pat[i]);
    lo = lf(lo, c);
    hi = lf(hi, c);
  }
  return {lo, std::max(lo, hi)};
}

size_t FmIndex::count(std::string_view pat) const {
  if (pat.empty() || pat.find('\0') != std::string_view::npos) return 0;
  auto [lo, hi] = range(pat);
  return hi - lo;
}

std::vector<FmIndex::Hit> FmIndex::locate(std::string_view pat) const {
  std::vector<Hit> out;
  if (pat.empty() || pat.find('\0') != std::string_view::npos) return out;
  auto [lo, hi] = range(pat);
  for (size_t i = lo; i < hi; i++) {
    size_t row = i, steps = 0;
    while (!marked_.get(row)) {
      row = lf(row, wm_.access(row));
      if (++steps > n_ || row >= n_) throw FormatError("fm walk");
    }
    size_t p = size_t(sa_.get(marked_.rank1(row))) + steps;
    auto it = std::upper_bound(doc_start_.begin(), doc_start_.end(), uint32_t(p));
    if (it == doc_start_.begin()) throw FormatError("fm position");
    out.push_back({uint32_t(it - doc_start_.begin() - 1), uint32_t(p) - *(it - 1)});
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::string FmIndex::extract(uint32_t doc) const {
  // From the row of the document's closing separator, LF steps spell the document backwards up to the previous one.
  if (doc >= doc_start_.size()) throw FormatError("fm document");
  size_t row = size_t(end_row_.get(doc));
  std::string o;
  for (;;) {
    if (row >= n_ || o.size() > n_) throw FormatError("fm walk");
    uint8_t c = wm_.access(row);
    if (!c) break;
    o += char(c);
    row = lf(row, c);
  }
  std::reverse(o.begin(), o.end());
  return o;
}

}  // namespace cc
