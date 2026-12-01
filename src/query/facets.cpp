#include "query/facets.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/rng.hpp"

namespace cc {

void HyperLogLog::add(uint64_t h) {
  size_t i = size_t(h >> (64 - p_));
  uint64_t rest = h << p_;
  uint8_t r = uint8_t(rest ? std::countl_zero(rest) + 1 : 64 - p_ + 1);
  reg_[i] = std::max(reg_[i], r);
}

void HyperLogLog::merge(const HyperLogLog& o) {
  for (size_t i = 0; i < reg_.size(); i++) reg_[i] = std::max(reg_[i], o.reg_[i]);
}

double HyperLogLog::estimate() const {
  double m = double(reg_.size()), z = 0;
  size_t zero = 0;
  for (uint8_t r : reg_) { z += std::ldexp(1.0, -int(r)); zero += r == 0; }
  double e = 0.7213 / (1 + 1.079 / m) * m * m / z;
  return e <= 2.5 * m && zero ? m * std::log(m / double(zero)) : e;
}

double HyperLogLog::standard_error() const { return 1.04 / std::sqrt(double(reg_.size())); }

void TDigest::add(double x, double w) {
  if (count() == 0) min_ = max_ = x;
  min_ = std::min(min_, x);
  max_ = std::max(max_, x);
  buf_.push_back({x, w});
  pending_ += w;
  if (buf_.size() > size_t(5 * c_)) compress();
}

void TDigest::merge(const TDigest& o) {
  for (auto* v : {&o.cs_, &o.buf_}) for (auto& c : *v) add(c.mean, c.w);
  if (o.count() > 0) { min_ = std::min(min_, o.min_); max_ = std::max(max_, o.max_); }
}

void TDigest::compress() {
  if (buf_.empty()) return;
  buf_.insert(buf_.end(), cs_.begin(), cs_.end());
  std::sort(buf_.begin(), buf_.end(), [](auto& a, auto& b) { return a.mean != b.mean ? a.mean < b.mean : a.w < b.w; });
  total_ += pending_;
  pending_ = 0;
  cs_.clear();
  auto k = [&](double q) { return c_ / 6.283185307179586 * std::asin(2 * std::clamp(q, 0.0, 1.0) - 1); };
  double done = 0;
  C cur = buf_[0];
  for (size_t i = 1; i < buf_.size(); i++) {
    if (k((done + cur.w + buf_[i].w) / total_) - k(done / total_) <= 1) {
      cur.mean += (buf_[i].mean - cur.mean) * buf_[i].w / (cur.w + buf_[i].w);
      cur.w += buf_[i].w;
    } else {
      done += cur.w;
      cs_.push_back(cur);
      cur = buf_[i];
    }
  }
  cs_.push_back(cur);
  buf_.clear();
}

size_t TDigest::centroids() { compress(); return cs_.size(); }

double TDigest::quantile(double q) {
  compress();
  if (cs_.empty()) return NAN;
  double target = std::clamp(q, 0.0, 1.0) * total_, before = 0;
  double px = min_, pw = 0;  // previous point on the interpolated curve
  for (auto& c : cs_) {
    double mid = before + c.w / 2;
    if (target <= mid) return mid > pw ? px + (c.mean - px) * (target - pw) / (mid - pw) : c.mean;
    px = c.mean;
    pw = mid;
    before += c.w;
  }
  return total_ > pw ? px + (max_ - px) * (target - pw) / (total_ - pw) : max_;
}

double TDigest::cdf(double x) {
  compress();
  if (cs_.empty()) return NAN;
  if (x < min_) return 0;
  if (x >= max_) return 1;
  double before = 0, px = min_, pw = 0;
  for (auto& c : cs_) {
    double mid = before + c.w / 2;
    if (x < c.mean) return (c.mean > px ? pw + (mid - pw) * (x - px) / (c.mean - px) : mid) / total_;
    px = c.mean;
    pw = mid;
    before += c.w;
  }
  return (max_ > px ? pw + (total_ - pw) * (x - px) / (max_ - px) : total_) / total_;
}

std::optional<double> FieldReader::number(const std::string& field, uint32_t doc) const {
  auto [v, d] = snap.locate(doc);
  int f = v->seg->field(field);
  if (f < 0) return std::nullopt;
  return v->seg->numbers(size_t(f)).get(d);
}

std::vector<std::string> FieldReader::keywords(const std::string& field, uint32_t doc) const {
  auto [v, d] = snap.locate(doc);
  int f = v->seg->field(field);
  std::vector<std::string> o;
  if (f < 0) return o;
  auto& k = v->seg->keywords(size_t(f));
  for (uint32_t x : k.get(d)) o.push_back(k.dict[x]);
  return o;
}

std::optional<std::pair<double, double>> FieldReader::geo(const std::string& field, uint32_t doc) const {
  auto [v, d] = snap.locate(doc);
  int f = v->seg->field(field);
  if (f < 0 || v->seg->fields()[size_t(f)].type != FieldType::Geo) return std::nullopt;
  return v->seg->geo(size_t(f), d);
}

namespace {

double need_number(const Json& p, const char* k, double fallback, bool required) {
  const Json* v = p.get(k);
  if (!v) {
    if (required) throw IndexError(std::string("aggregation needs \"") + k + "\"");
    return fallback;
  }
  if (v->kind != Json::Num) throw IndexError(std::string("\"") + k + "\" must be a number");
  return v->num;
}

Json one(const Snapshot& s, const std::vector<uint32_t>& docs, const std::string& kind, const Json& p, const Json* sub) {
  FieldReader r{s};
  const Json* fj = p.get("field");
  if (!fj || fj->kind != Json::Str) throw IndexError("aggregation needs \"field\"");
  const std::string& f = fj->str;
  int fi = s.cfg.field(f);
  if (fi < 0) throw IndexError("unknown field \"" + f + "\"");
  FieldType t = s.cfg.fields[size_t(fi)].type;
  auto need = [&](FieldType x) { if (t != x) throw IndexError(kind + " needs a " + type_name(x) + " field; \"" + f + "\" is " + type_name(t)); };
  Json out = Json::object(), buckets = Json::array();
  auto bucket = [&](Json b, const std::vector<uint32_t>& d) {
    b.set("count", d.size());
    if (sub) b.set("aggs", aggregate(s, d, *sub));
    buckets.push(std::move(b));
  };
  if (kind == "terms") {
    need(FieldType::Keyword);
    std::map<std::string, std::vector<uint32_t>> m;
    size_t missing = 0;
    for (uint32_t d : docs) {
      auto ks = r.keywords(f, d);
      missing += ks.empty();
      for (auto& k : ks) m[k].push_back(d);
    }
    std::vector<std::pair<std::string, const std::vector<uint32_t>*>> v;
    for (auto& [k, d] : m) v.push_back({k, &d});
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second->size() > b.second->size(); });
    size_t size = size_t(std::max(0.0, need_number(p, "size", 10, false))), other = 0;
    for (size_t i = 0; i < v.size(); i++) {
      if (i < size) bucket(Json::object().set("key", v[i].first), *v[i].second);
      else other += v[i].second->size();
    }
    return out.set("buckets", buckets).set("other", other).set("missing", missing);
  }
  if (kind == "histogram" || kind == "date_histogram" || kind == "ranges") {
    need(FieldType::Number);
    std::map<double, std::vector<uint32_t>> m;
    double step = 0;
    std::string unit;
    std::vector<double> edges;
    if (kind == "histogram") {
      step = need_number(p, "interval", 0, true);
      if (!(step > 0)) throw IndexError("\"interval\" must be positive");
    } else if (kind == "date_histogram") {
      const Json* u = p.get("interval");
      unit = u && u->kind == Json::Str ? u->str : "";
      if (unit != "day" && unit != "month" && unit != "year") throw IndexError("\"interval\" must be day, month or year");
    } else {
      const Json* e = p.get("edges");
      if (!e || e->kind != Json::Arr || e->arr.size() < 2) throw IndexError("\"edges\" must list at least two numbers");
      for (auto& x : e->arr) {
        if (x.kind != Json::Num || (!edges.empty() && x.num <= edges.back())) throw IndexError("\"edges\" must be increasing numbers");
        edges.push_back(x.num);
      }
    }
    for (uint32_t d : docs) {
      auto v = r.number(f, d);
      if (!v) continue;
      if (step > 0) m[std::floor(*v / step) * step].push_back(d);
      else if (!unit.empty()) {
        std::string day = date_string(*v);
        m[*parse_date(unit == "day" ? day : day.substr(0, unit == "month" ? 7 : 4))].push_back(d);
      } else {
        auto it = std::upper_bound(edges.begin(), edges.end(), *v);
        if (it != edges.begin() && it != edges.end()) m[*(it - 1)].push_back(d);
      }
    }
    for (auto& [k, d] : m) {
      Json b = Json::object();
      if (unit.empty()) b.set("key", k);
      else b.set("key", date_string(k).substr(0, unit == "day" ? 10 : unit == "month" ? 7 : 4));
      bucket(b, d);
    }
    return out.set("buckets", buckets);
  }
  if (kind == "geo_grid") {
    need(FieldType::Geo);
    double n = need_number(p, "cells", 18, false);
    if (!(n >= 1 && n <= 4096)) throw IndexError("\"cells\" must be 1 to 4096");
    std::map<std::pair<int, int>, std::vector<uint32_t>> m;
    for (uint32_t d : docs)
      if (auto g = r.geo(f, d))
        m[{int(std::min(n - 1, std::floor((g->first + 90) / 180 * n))), int(std::min(2 * n - 1, std::floor((g->second + 180) / 360 * 2 * n)))}].push_back(d);
    for (auto& [k, d] : m)
      bucket(Json::object().set("south", k.first * 180 / n - 90).set("west", k.second * 180 / n - 180).set("degrees", 180 / n), d);
    return out.set("buckets", buckets);
  }
  if (kind == "cardinality") {
    HyperLogLog h;
    for (uint32_t d : docs) {
      if (t == FieldType::Number) { if (auto v = r.number(f, d)) h.add(mix64(sortable(*v) + 0x9E3779B97F4A7C15ull)); }
      else for (auto& k : r.keywords(f, d)) h.add(hash64(k.data(), k.size()));
    }
    return out.set("value", h.estimate()).set("standard_error", h.standard_error());
  }
  if (kind == "stats" || kind == "percentiles") {
    need(FieldType::Number);
    TDigest td;
    double n = 0, sum = 0, lo = INFINITY, hi = -INFINITY, mean = 0, m2 = 0;
    for (uint32_t d : docs)
      if (auto v = r.number(f, d)) {
        n++;
        sum += *v;
        lo = std::min(lo, *v);
        hi = std::max(hi, *v);
        double dl = *v - mean;
        mean += dl / n;
        m2 += dl * (*v - mean);
        td.add(*v);
      }
    if (kind == "stats") {
      out.set("count", n);
      if (n > 0) out.set("sum", sum).set("min", lo).set("max", hi).set("mean", mean).set("variance", m2 / n);
      return out;
    }
    const Json* ps = p.get("percents");
    std::vector<double> want{1, 25, 50, 75, 99};
    if (ps) {
      want.clear();
      for (auto& x : ps->arr) { if (x.kind != Json::Num || x.num < 0 || x.num > 100) throw IndexError("\"percents\" must be 0 to 100"); want.push_back(x.num); }
    }
    for (double q : want) out.set(format_number(q), n > 0 ? Json(td.quantile(q / 100)) : Json());
    return out;
  }
  throw IndexError("unknown aggregation \"" + kind + "\"");
}

}  // namespace

Json aggregate(const Snapshot& s, const std::vector<uint32_t>& docs, const Json& spec) {
  if (spec.kind != Json::Obj) throw IndexError("aggregations must be an object");
  Json out = Json::object();
  for (auto& [name, a] : spec.obj) {
    const Json* sub = nullptr;
    const std::pair<std::string, Json>* kind = nullptr;
    if (a.kind != Json::Obj) throw IndexError("aggregation \"" + name + "\" must be an object");
    for (auto& kv : a.obj) {
      if (kv.first == "aggs") sub = &kv.second;
      else if (kind) throw IndexError("aggregation \"" + name + "\" has two kinds");
      else kind = &kv;
    }
    if (!kind) throw IndexError("aggregation \"" + name + "\" has no kind");
    out.set(name, one(s, docs, kind->first, kind->second, sub));
  }
  return out;
}

std::vector<SortKey> parse_sort(const std::string& s) {
  std::vector<SortKey> o;
  for (size_t i = 0; i <= s.size();) {
    size_t e = std::min(s.find(',', i), s.size());
    std::string p = s.substr(i, e - i);
    SortKey k;
    size_t c = p.find(':');
    k.field = p.substr(0, c);
    std::string dir = c == std::string::npos ? "" : p.substr(c + 1);
    if (k.field.empty() || (dir != "" && dir != "asc" && dir != "desc")) throw IndexError("sort is field[:asc|desc],...");
    k.descending = dir == "desc" || (dir.empty() && k.field == "_score");
    o.push_back(k);
    i = e + 1;
  }
  return o;
}

std::vector<Hit> sort_hits(const Snapshot& s, std::vector<Hit> hits, const std::vector<SortKey>& keys, size_t k, std::optional<uint32_t> after) {
  FieldReader r{s};
  struct Row { Hit h; std::vector<std::pair<int, std::pair<double, std::string>>> v; };
  std::vector<Row> rows;
  for (auto& h : hits) {
    Row x{h, {}};
    for (auto& key : keys) {
      int f = s.cfg.field(key.field);
      if (key.field == "_score") x.v.push_back({0, {h.score, ""}});
      else if (key.field == "_doc") x.v.push_back({0, {double(h.doc), ""}});
      else if (f < 0) throw IndexError("unknown sort field \"" + key.field + "\"");
      else if (s.cfg.fields[size_t(f)].type == FieldType::Number) {
        auto v = r.number(key.field, h.doc);
        x.v.push_back({v ? 0 : 1, {v.value_or(0), ""}});
      } else if (s.cfg.fields[size_t(f)].type == FieldType::Keyword) {
        auto v = r.keywords(key.field, h.doc);
        x.v.push_back({v.empty() ? 1 : 0, {0, v.empty() ? "" : v[0]}});
      } else throw IndexError("cannot sort by " + std::string(type_name(s.cfg.fields[size_t(f)].type)) + " field \"" + key.field + "\"");
    }
    rows.push_back(std::move(x));
  }
  auto less = [&](const Row& a, const Row& b) {
    for (size_t i = 0; i < keys.size(); i++) {
      if (a.v[i].first != b.v[i].first) return a.v[i].first < b.v[i].first;
      if (a.v[i].second != b.v[i].second) return (a.v[i].second < b.v[i].second) != keys[i].descending;
    }
    return a.h.doc < b.h.doc;
  };
  std::sort(rows.begin(), rows.end(), less);
  size_t from = 0;
  if (after) {
    while (from < rows.size() && rows[from].h.doc != *after) from++;
    from = std::min(rows.size(), from + 1);
  }
  std::vector<Hit> o;
  for (size_t i = from; i < rows.size() && o.size() < k; i++) o.push_back(rows[i].h);
  return o;
}

std::vector<Hit> collapse_hits(const Snapshot& s, const std::vector<Hit>& ranked, const std::string& field, size_t k) {
  FieldReader r{s};
  int f = s.cfg.field(field);
  if (f < 0) throw IndexError("unknown collapse field \"" + field + "\"");
  bool num = s.cfg.fields[size_t(f)].type == FieldType::Number;
  std::set<std::string> seen;
  std::vector<Hit> o;
  for (auto& h : ranked) {
    if (o.size() >= k) break;
    std::string key;
    if (num) { if (auto v = r.number(field, h.doc)) key = "n" + format_number(*v); }
    else if (auto v = r.keywords(field, h.doc); !v.empty()) key = "k" + v[0];
    if (key.empty() || seen.insert(key).second) o.push_back(h);
  }
  return o;
}

}  // namespace cc
