// The index: a memtable, a list of immutable segments in insertion order, deletions, crash-safe commits and merges.
// Only adjacent segments are merged, so document order is always insertion order and ties in scores stay stable.
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>

#include "index/segment.hpp"
#include "index/storage.hpp"

namespace cc {

struct SegmentView {
  std::shared_ptr<const Segment> seg;
  std::shared_ptr<const Roaring> dead;  // null when nothing is deleted
  uint32_t base = 0;
  bool live(uint32_t d) const { return !dead || !dead->contains(d); }
};

// A consistent point-in-time view; safe to use from any thread for as long as it is held.
struct Snapshot {
  std::vector<SegmentView> segs;
  Config cfg;
  uint32_t max_doc = 0;
  uint64_t generation = 0;
  size_t live_docs() const;
  std::pair<const SegmentView*, uint32_t> locate(uint32_t doc) const;
  std::string source(uint32_t doc) const;
  std::string id(uint32_t doc) const;
  uint64_t seq(uint32_t doc) const;
};
using SnapshotPtr = std::shared_ptr<const Snapshot>;

struct MergePolicy {
  size_t factor = 4;       // segments per merge
  size_t floor_docs = 64;  // smaller segments count as this size
};

class Index {
 public:
  // Opens the newest valid commit, or starts an empty index. `create` supplies the configuration for a new index.
  Index(std::shared_ptr<Directory> dir, Config create = {}, MergePolicy policy = {});
  const Config& config() const { return cfg_; }
  // Adds or replaces by id. Returns the sequence number.
  uint64_t put(const Json& doc, std::optional<uint64_t> seq = std::nullopt);
  bool erase(const std::string& id);
  void flush();        // memtable to a segment, visible to new snapshots, not yet durable
  uint64_t commit();   // flush and make durable; returns the generation
  bool merge_step(bool force = false);  // one merge; safe to call from a background thread
  void merge_all();    // down to a single segment
  SnapshotPtr snapshot() const;
  std::vector<std::string> check() const;  // problems found, empty when healthy
  size_t segments() const;
  size_t memtable_bytes() const { return mem_.bytes; }

 private:
  struct State {
    std::shared_ptr<const Segment> seg;
    std::string file, del_file;
    // dead: every deletion so far. shown: those published at the last flush, so that the deletion half of an update is
    // never visible before its replacement. saved_dead: what is on disk in del_file.
    std::shared_ptr<const Roaring> dead, shown, saved_dead;
    uint32_t crc = 0;
    bool synced = false;
  };
  void load(const std::string& manifest);
  bool erase_locked(const std::string& id);
  void flush_locked();
  void publish();
  std::string next_name(const char* prefix);
  std::optional<std::pair<size_t, size_t>> pick(bool force) const;
  std::shared_ptr<Directory> dir_;
  MergePolicy policy_;
  Config cfg_;
  Analyzer an_;
  mutable std::mutex mu_, merge_mu_;
  SegmentData mem_;
  Roaring mem_dead_;
  std::unordered_map<std::string, uint32_t> mem_ids_;
  std::vector<State> segs_;
  std::set<std::string> merging_;
  SnapshotPtr snap_;
  std::string skipped_;  // a newer commit that could not be read when the index was opened
  uint64_t generation_ = 0, next_file_ = 0, next_seq_ = 0;
};

}  // namespace cc
