// Shards and replicas inside one process: routing, scatter-gather with global statistics, consistent snapshots,
// replica failure and incremental re-indexing into a different number of shards.
#pragma once
#include "query/search.hpp"

namespace cc {

struct ClusterHit {
  std::string id;
  uint64_t seq;
  double score;
  size_t shard;
  uint32_t doc;
};

class Cluster {
 public:
  Cluster(size_t shards, size_t replicas, Config cfg, MergePolicy policy = {});
  size_t shards() const { return groups_.size(); }
  void put(const Json& doc);              // every live replica; routed by "parent" when present, else by "id"
  bool erase(const std::string& id);
  void refresh();                          // flush all replicas; publishes one consistent view
  void merge();
  void fail(size_t shard, size_t replica); // takes a replica out of service
  void recover(size_t shard, size_t replica);  // rebuilds it from a live peer
  // One snapshot per shard, all taken at the same point in the write history.
  struct View { std::vector<SnapshotPtr> shard; Config cfg; size_t log = 0; };  // log: writes included
  View view() const;
  std::vector<ClusterHit> search(const View& v, const QPtr& q, size_t k, SearchOptions o = {}, size_t threads = 4) const;
  size_t count(const View& v, const QPtr& q) const;
  // Copies a view into a new cluster in batches, then replays writes that arrived meanwhile from the log.
  class Reindex {
   public:
    Reindex(const Cluster& from, size_t shards, size_t replicas);
    bool step(size_t batch);  // false when everything, including late writes, has been copied
    Cluster& target() { return *to_; }
   private:
    const Cluster& from_;
    View view_;
    std::unique_ptr<Cluster> to_;
    struct Item { uint64_t seq; size_t shard; uint32_t doc; };
    std::vector<Item> todo_;  // live documents in sequence order, which keeps ties stable in the target
    size_t at_ = 0, log_at_ = 0;
  };
  Config config() const;

 private:
  struct Op { bool put; Json doc; std::string id; uint64_t seq; };
  struct Replica { std::shared_ptr<Index> index; bool up = true; };
  size_t route(const std::string& key) const;
  void apply(const Op& op);
  Replica& primary(size_t shard);
  std::vector<std::vector<Replica>> groups_;
  std::map<std::string, size_t> home_;  // where each id lives
  MergePolicy policy_;
  Config cfg_;
  uint64_t seq_ = 0;
  std::vector<Op> log_;
  View view_;
};

}  // namespace cc
