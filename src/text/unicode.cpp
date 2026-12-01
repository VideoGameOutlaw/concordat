#include "text/unicode.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <span>

namespace cc {

namespace {

struct Decomp { uint32_t c, a, b; bool compose; };
struct Pair { uint32_t c, v; };
struct Range { uint32_t lo, hi; Cls k; };
#include "text/unicode_tables.inc"

template <size_t N>
std::span<const Pair> lookup(const Pair (&t)[N], uint32_t c) {
  auto lo = std::lower_bound(std::begin(t), std::end(t), c, [](const Pair& p, uint32_t x) { return p.c < x; });
  auto hi = lo;
  while (hi != std::end(t) && hi->c == c) ++hi;
  return {lo, hi};
}

int ccc(char32_t c) {
  auto p = lookup(kCcc, c);
  return p.empty() ? 0 : int(p[0].v);
}

void decompose(char32_t c, Cps& o) {
  if (c >= 0xAC00 && c <= 0xD7A3) {
    uint32_t s = c - 0xAC00;
    o += char32_t(0x1100 + s / 588);
    o += char32_t(0x1161 + s % 588 / 28);
    if (s % 28) o += char32_t(0x11A7 + s % 28);
    return;
  }
  auto it = std::lower_bound(std::begin(kDecomp), std::end(kDecomp), c, [](const Decomp& d, uint32_t x) { return d.c < x; });
  if (it != std::end(kDecomp) && it->c == c) {
    decompose(it->a, o);
    if (it->b) o += char32_t(it->b);
  } else {
    o += c;
  }
}

char32_t compose(char32_t a, char32_t b) {
  if (a >= 0x1100 && a < 0x1113 && b >= 0x1161 && b < 0x1176) return 0xAC00 + ((a - 0x1100) * 21 + (b - 0x1161)) * 28;
  if (a >= 0xAC00 && a <= 0xD7A3 && (a - 0xAC00) % 28 == 0 && b > 0x11A7 && b < 0x11C3) return a + (b - 0x11A7);
  static const auto m = [] {
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> t;
    for (auto& d : kDecomp)
      if (d.compose && d.b) t[{d.a, d.b}] = d.c;
    return t;
  }();
  auto it = m.find({a, b});
  return it == m.end() ? 0 : it->second;
}

}  // namespace

size_t utf8_error(std::string_view s) {
  for (size_t i = 0; i < s.size();) {
    uint8_t c = uint8_t(s[i]);
    size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (!n || n > s.size() - i) return i;
    for (size_t k = 1; k < n; k++)
      if ((uint8_t(s[i + k]) & 0xC0) != 0x80) return i;
    if (n > 2) {
      uint8_t d = uint8_t(s[i + 1]);
      if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d >= 0xA0) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d >= 0x90)) return i;
    }
    i += n;
  }
  return std::string_view::npos;
}

char32_t utf8_next(std::string_view s, size_t& i) {
  uint8_t c = uint8_t(s[i]);
  size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
  if (!n || n > s.size() - i || utf8_error(s.substr(i, n)) != std::string_view::npos) {
    i++;
    return 0xFFFD;
  }
  char32_t v = n == 1 ? c : c & (0x7F >> n);
  for (size_t k = 1; k < n; k++) v = v << 6 | (uint8_t(s[i + k]) & 0x3F);
  i += n;
  return v;
}

void utf8_put(std::string& o, char32_t c) {
  if (c < 0x80) o += char(c);
  else if (c < 0x800) { o += char(0xC0 | c >> 6); o += char(0x80 | (c & 63)); }
  else if (c < 0x10000) { o += char(0xE0 | c >> 12); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
  else { o += char(0xF0 | c >> 18); o += char(0x80 | (c >> 12 & 63)); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
}

Cps utf8_decode(std::string_view s) {
  Cps o;
  for (size_t i = 0; i < s.size();) o += utf8_next(s, i);
  return o;
}

std::string utf8_encode(const Cps& c) {
  std::string o;
  for (char32_t x : c) utf8_put(o, x);
  return o;
}

Cps nfd(const Cps& s) {
  Cps o;
  for (char32_t c : s) decompose(c, o);
  for (size_t i = 1; i < o.size(); i++)
    for (size_t j = i; j > 0 && ccc(o[j]) && ccc(o[j - 1]) > ccc(o[j]); j--) std::swap(o[j], o[j - 1]);
  return o;
}

Cps nfc(const Cps& s) {
  Cps d = nfd(s), o;
  size_t starter = Cps::npos;
  int last = -1;
  for (char32_t c : d) {
    int k = ccc(c);
    if (starter != Cps::npos && last < k) {
      if (char32_t m = compose(o[starter], c)) { o[starter] = m; continue; }
    }
    if (k == 0) { starter = o.size(); last = -1; } else last = k;
    o += c;
  }
  return o;
}

Cps compat(const Cps& s) {
  Cps o;
  for (char32_t c : s) {
    auto p = c >= 0xFB00 ? lookup(kCompat, c) : std::span<const Pair>{};
    if (p.empty()) {
      if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;
      o += c;
    } else {
      for (auto& x : p) o += char32_t(x.v);
    }
  }
  return o;
}

Cps case_fold(const Cps& s) {
  Cps o;
  for (char32_t c : s) {
    auto p = lookup(kFold, c);
    if (p.empty()) o += c;
    for (auto& x : p) o += char32_t(x.v);
  }
  return o;
}

Cps strip_marks(const Cps& s) {
  Cps o;
  for (char32_t c : nfd(s))
    if (!ccc(c)) o += c;
  return o;
}

Cls classify(char32_t c) {
  auto it = std::upper_bound(std::begin(kClass), std::end(kClass), c, [](uint32_t x, const Range& r) { return x < r.lo; });
  if (it == std::begin(kClass)) return Cls::Other;
  --it;
  return c <= it->hi ? it->k : Cls::Other;
}

std::vector<Word> segment_words(std::string_view s) {
  struct Ch { char32_t c; size_t at; Cls k; };
  std::vector<Ch> v;
  for (size_t i = 0; i < s.size();) {
    size_t at = i;
    char32_t c = utf8_next(s, i);
    v.push_back({c, at, classify(c)});
  }
  std::vector<Word> out;
  auto attach = [&](size_t j) { while (j < v.size() && (v[j].k == Cls::Mark || v[j].c == 0x200D)) j++; return j; };
  auto alnum = [](Cls k) { return k == Cls::Letter || k == Cls::Digit; };
  size_t n = v.size();
  for (size_t i = 0; i < n;) {
    Cls k = v[i].k;
    if (k == Cls::Other || k == Cls::Mark) { i++; continue; }
    size_t j = attach(i + 1);
    bool letter = k != Cls::Digit;
    if (alnum(k)) {
      Cls last = k;
      for (;;) {
        if (j >= n) break;
        char32_t c = v[j].c;
        if (alnum(v[j].k)) { last = v[j].k; }
        else if (c == '_' && j + 1 < n && alnum(v[j + 1].k)) { last = v[j + 1].k; j++; }
        else if ((c == '\'' || c == 0x2019 || c == 0xB7) && last == Cls::Letter && j + 1 < n && v[j + 1].k == Cls::Letter) { j++; }
        else if ((c == '.' || c == ',') && last == Cls::Digit && j + 1 < n && v[j + 1].k == Cls::Digit) { j++; }
        else break;
        letter |= last == Cls::Letter;
        j = attach(j + 1);
      }
    } else if (k == Cls::Kata) {
      while (j < n && v[j].k == Cls::Kata) j = attach(j + 1);
    }
    out.push_back({v[i].at, j < n ? v[j].at : s.size(), !letter});
    i = j;
  }
  return out;
}

}  // namespace cc
