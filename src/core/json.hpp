// A small JSON value with ordered object keys, a strict parser (depth-limited, position in errors) and a writer.
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cc {

struct JsonError : std::runtime_error {
  size_t pos;
  JsonError(const std::string& m, size_t p) : std::runtime_error(m + " at byte " + std::to_string(p)), pos(p) {}
};

struct Json {
  enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::vector<Json> arr;
  std::vector<std::pair<std::string, Json>> obj;

  Json() = default;
  Json(bool v) : kind(Bool), b(v) {}
  Json(double v) : kind(Num), num(v) {}
  Json(int v) : kind(Num), num(v) {}
  Json(size_t v) : kind(Num), num(double(v)) {}
  Json(const char* s) : kind(Str), str(s) {}
  Json(std::string s) : kind(Str), str(std::move(s)) {}
  static Json array() { Json j; j.kind = Arr; return j; }
  static Json object() { Json j; j.kind = Obj; return j; }
  const Json* get(std::string_view k) const {
    for (auto& [n, v] : obj)
      if (n == k) return &v;
    return nullptr;
  }
  Json& set(std::string k, Json v) {
    for (auto& [n, w] : obj)
      if (n == k) { w = std::move(v); return *this; }
    obj.emplace_back(std::move(k), std::move(v));
    return *this;
  }
  Json& push(Json v) { arr.push_back(std::move(v)); return *this; }
  std::string dump() const;
  static Json parse(std::string_view s);
};

std::string format_number(double v);

}  // namespace cc
