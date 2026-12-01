#include "core/json.hpp"

#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace cc {

namespace {

struct Parser {
  std::string_view s;
  size_t i = 0;
  [[noreturn]] void fail(const std::string& m) const { throw JsonError(m, i); }
  void ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
  }
  bool eat(char c) {
    if (i < s.size() && s[i] == c) { i++; return true; }
    return false;
  }
  unsigned hex4() {
    unsigned v = 0;
    for (int k = 0; k < 4; k++) {
      if (i >= s.size()) fail("unfinished unicode escape");
      char c = s[i++];
      unsigned d;
      if (c >= '0' && c <= '9') d = unsigned(c - '0');
      else if (c >= 'a' && c <= 'f') d = unsigned(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') d = unsigned(c - 'A' + 10);
      else { i--; fail("bad hex digit"); }
      v = v * 16 + d;
    }
    return v;
  }
  void put(std::string& o, unsigned c) {
    if (c < 0x80) o += char(c);
    else if (c < 0x800) { o += char(0xC0 | c >> 6); o += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { o += char(0xE0 | c >> 12); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
    else { o += char(0xF0 | c >> 18); o += char(0x80 | (c >> 12 & 63)); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
  }
  std::string string() {
    if (!eat('"')) fail("expected a string");
    std::string o;
    for (;;) {
      if (i >= s.size()) fail("unfinished string");
      char c = s[i++];
      if (c == '"') return o;
      if (uint8_t(c) < 0x20) { i--; fail("control character in string"); }
      if (c != '\\') { o += c; continue; }
      if (i >= s.size()) fail("unfinished escape");
      switch (s[i++]) {
        case '"': o += '"'; break;
        case '\\': o += '\\'; break;
        case '/': o += '/'; break;
        case 'b': o += '\b'; break;
        case 'f': o += '\f'; break;
        case 'n': o += '\n'; break;
        case 'r': o += '\r'; break;
        case 't': o += '\t'; break;
        case 'u': {
          unsigned u = hex4();
          if (u >= 0xD800 && u < 0xDC00) {
            if (!(eat('\\') && eat('u'))) fail("lone high surrogate");
            unsigned l = hex4();
            if (l < 0xDC00 || l > 0xDFFF) fail("lone high surrogate");
            u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00);
          } else if (u >= 0xDC00 && u < 0xE000) fail("lone low surrogate");
          put(o, u);
          break;
        }
        default: i--; fail("unknown escape");
      }
    }
  }
  Json value(int depth) {
    if (depth > 64) fail("nesting deeper than 64");
    ws();
    if (i >= s.size()) fail("unexpected end");
    char c = s[i];
    if (c == '{') {
      i++;
      Json o = Json::object();
      ws();
      if (eat('}')) return o;
      do {
        ws();
        std::string k = string();
        ws();
        if (!eat(':')) fail("expected ':'");
        o.obj.emplace_back(std::move(k), value(depth + 1));
        ws();
      } while (eat(','));
      if (!eat('}')) fail("expected ',' or '}'");
      return o;
    }
    if (c == '[') {
      i++;
      Json a = Json::array();
      ws();
      if (eat(']')) return a;
      do { a.arr.push_back(value(depth + 1)); ws(); } while (eat(','));
      if (!eat(']')) fail("expected ',' or ']'");
      return a;
    }
    if (c == '"') return Json(string());
    for (auto [w, v] : {std::pair{"true", Json(true)}, {"false", Json(false)}, {"null", Json()}})
      if (s.substr(i, std::string_view(w).size()) == w) { i += std::string_view(w).size(); return v; }
    size_t st = i;
    eat('-');
    auto digits = [&] { size_t d = i; while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++; return i - d; };
    size_t int_at = i, n = digits();
    if (!n || (n > 1 && s[int_at] == '0')) { i = st; fail("unexpected character"); }
    if (eat('.') && !digits()) fail("digits expected after '.'");
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      i++;
      if (!eat('+')) eat('-');
      if (!digits()) fail("digits expected in exponent");
    }
    double v = std::strtod(std::string(s.substr(st, i - st)).c_str(), nullptr);
    if (!std::isfinite(v)) fail("number out of range");
    return Json(v);
  }
};

void quote(std::string& o, const std::string& s) {
  o += '"';
  for (char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c == '\n') o += "\\n";
    else if (c == '\t') o += "\\t";
    else if (c == '\r') o += "\\r";
    else if (uint8_t(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += c;
  }
  o += '"';
}

void write(std::string& o, const Json& j) {
  switch (j.kind) {
    case Json::Null: o += "null"; break;
    case Json::Bool: o += j.b ? "true" : "false"; break;
    case Json::Num: o += format_number(j.num); break;
    case Json::Str: quote(o, j.str); break;
    case Json::Arr:
      o += '[';
      for (size_t i = 0; i < j.arr.size(); i++) { if (i) o += ','; write(o, j.arr[i]); }
      o += ']';
      break;
    case Json::Obj:
      o += '{';
      for (size_t i = 0; i < j.obj.size(); i++) {
        if (i) o += ',';
        quote(o, j.obj[i].first);
        o += ':';
        write(o, j.obj[i].second);
      }
      o += '}';
      break;
  }
}

}  // namespace

std::string format_number(double v) {
  if (!std::isfinite(v)) return "null";
  if (v == std::floor(v) && std::fabs(v) < 1e15) return std::to_string(int64_t(v));
  char b[40];
  for (int p = 6; p <= 17; p++) {
    std::snprintf(b, sizeof b, "%.*g", p, v);
    if (std::strtod(b, nullptr) == v) break;
  }
  return b;
}

std::string Json::dump() const {
  std::string o;
  write(o, *this);
  return o;
}

Json Json::parse(std::string_view s) {
  Parser p{s};
  Json v = p.value(0);
  p.ws();
  if (p.i != s.size()) p.fail("trailing characters");
  return v;
}

}  // namespace cc
