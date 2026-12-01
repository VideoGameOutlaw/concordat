#include "dist/cluster.hpp"

#include <algorithm>
#include <atomic>
#include <thread>

namespace cc {

Cluster::Cluster(size_t shards, size_t replicas, Config cfg, MergePolicy policy) : policy_(policy), cfg_(std::move(cfg)) {
  if (cfg_.fields.empty()) cfg_.fields = {{"id", FieldType::Keyword, 0}};
  for (size_t s = 0; s < shards; s++) {
    auto& g = groups_.emplace_back();
    for (size_t r = 0; r < replicas; r++) g.push_back({std::make_shared<Index>(std::make_shared<SimDirectory>(), cfg_, policy), true});
  }
  refresh();
}

size_t Cluster::route(const std::string& key) const { return size_t(hash64(key.data(), key.size()) % groups_.size()); }

Cluster::Replica& Cluster::primary(size_t s) {
  for (auto& r : groups_[s]) if (r.up) return r;
  throw IndexError("shard " + std::to_string(s) + " has no live replica");
}

void Cluster::apply(const Op& op) {
  auto old = home_.find(op.id);
  if (!op.put) {
    if (old == home_.end()) return;
    for (auto& r : groups_[old->second]) if (r.up) r.index->erase(op.id);
    home_.erase(old);
    return;
  }
  const Json* parent = op.doc.get("parent");
  size_t s = route(parent && parent->kind == Json::Str ? parent->str : op.id);
  if (old != home_.end() && old->second != s)
    for (auto& r : groups_[old->second]) if (r.up) r.index->erase(op.id);
  primary(s);
  for (auto& r : groups_[s]) if (r.up) r.index->put(op.doc, op.seq);
  home_[op.id] = s;
  // Field definitions learned by one shard are the cluster's.
  for (auto& f : primary(s).index->config().fields) if (cfg_.field(f.name) < 0) cfg_.fields.push_back(f);
}

void Cluster::put(const Json& doc) {
  const Json* id = doc.get("id");
  if (!id || id->kind != Json::Str) throw IndexError("a document needs a string \"id\"");
  // Validate against the cluster's fields before any replica sees it.
  SegmentData probe;
  Config c = cfg_;
  probe.add(doc, 0, c, Analyzer(c.analyzer));
  Op op{true, doc, id->str, seq_++};
  apply(op);
  log_.push_back(std::move(op));
}

bool Cluster::erase(const std::string& id) {
  bool had = home_.count(id) > 0;
  Op op{false, Json(), id, seq_++};
  apply(op);
  log_.push_back(std::move(op));
  return had;
}

void Cluster::refresh() {
  View v;
  v.cfg = cfg_;
  v.log = log_.size();
  for (size_t s = 0; s < groups_.size(); s++) {
    for (auto& r : groups_[s]) if (r.up) r.index->flush();
    v.shard.push_back(primary(s).index->snapshot());
  }
  view_ = std::move(v);
}

void Cluster::merge() {
  for (auto& g : groups_) for (auto& r : g) if (r.up) while (r.index->merge_step()) {}
}

void Cluster::fail(size_t s, size_t r) { groups_[s][r].up = false; }

void Cluster::recover(size_t s, size_t r) {
  auto& peer = primary(s);
  peer.index->flush();
  auto snap = peer.index->snapshot();
  auto fresh = std::make_shared<Index>(std::make_shared<SimDirectory>(), snap->cfg, policy_);
  for (uint32_t d = 0; d < snap->max_doc; d++) {
    auto [v, local] = snap->locate(d);
    if (v->live(local)) fresh->put(Json::parse(snap->source(d)), snap->seq(d));
  }
  fresh->flush();
  groups_[s][r] = {fresh, true};
}

Cluster::View Cluster::view() const { return view_; }
Config Cluster::config() const { return cfg_; }

std::vector<ClusterHit> Cluster::search(const View& v, const QPtr& q, size_t k, SearchOptions o, size_t threads) const {
  std::vector<std::vector<ClusterHit>> part(v.shard.size());
  std::atomic<size_t> next{0};
  auto work = [&] {
    for (size_t s; (s = next++) < v.shard.size();) {
      Searcher in(v.shard[s], o, v.shard);
      for (auto& h : in.search(q, k)) part[s].push_back({v.shard[s]->id(h.doc), v.shard[s]->seq(h.doc), h.score, s, h.doc});
    }
  };
  std::vector<std::thread> pool;
  for (size_t t = 1; t < std::min({threads, v.shard.size(), size_t(4)}); t++) pool.emplace_back(work);
  work();
  for (auto& t : pool) t.join();
  std::vector<ClusterHit> all;
  for (auto& p : part) all.insert(all.end(), p.begin(), p.end());
  // Inside a shard documents are in sequence order, so each shard's cut is the same cut a single index would make.
  std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.score != b.score ? a.score > b.score : a.seq < b.seq; });
  if (all.size() > k) all.resize(k);
  return all;
}

size_t Cluster::count(const View& v, const QPtr& q) const {
  size_t n = 0;
  for (auto& s : v.shard) n += Searcher(s, {}, v.shard).count(q);
  return n;
}

Cluster::Reindex::Reindex(const Cluster& from, size_t shards, size_t replicas) : from_(from), view_(from.view()), log_at_(view_.log) {
  Config c;
  c.analyzer = from.cfg_.analyzer;
  c.trigrams = from.cfg_.trigrams;
  c.fm = from.cfg_.fm;
  c.keyword_fields = from.cfg_.keyword_fields;
  c.fields = view_.cfg.fields;
  to_ = std::make_unique<Cluster>(shards, replicas, c, from.policy_);
  for (size_t s = 0; s < view_.shard.size(); s++)
    for (uint32_t d = 0; d < view_.shard[s]->max_doc; d++) {
      auto [v, local] = view_.shard[s]->locate(d);
      if (v->live(local)) todo_.push_back({v->seg->seq(local), s, d});
    }
  std::sort(todo_.begin(), todo_.end(), [](auto& a, auto& b) { return a.seq < b.seq; });
}

bool Cluster::Reindex::step(size_t batch) {
  for (; batch && at_ < todo_.size(); at_++, batch--) {
    auto& t = todo_[at_];
    auto& s = view_.shard[t.shard];
    to_->apply({true, Json::parse(s->source(t.doc)), s->id(t.doc), t.seq});
  }
  for (; batch && at_ == todo_.size() && log_at_ < from_.log_.size(); batch--) to_->apply(from_.log_[log_at_++]);
  to_->seq_ = std::max(to_->seq_, from_.seq_);
  return at_ < todo_.size() || log_at_ < from_.log_.size();
}

}  // namespace cc
