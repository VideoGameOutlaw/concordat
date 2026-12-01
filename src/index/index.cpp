#include "index/index.hpp"

#include <algorithm>
#include <cmath>

namespace cc {

size_t Snapshot::live_docs() const {
  size_t n = 0;
  for (auto& s : segs) n += s.seg->docs() - (s.dead ? s.dead->cardinality() : 0);
  return n;
}

std::pair<const SegmentView*, uint32_t> Snapshot::locate(uint32_t doc) const {
  if (doc >= max_doc) throw IndexError("document number out of range");
  size_t lo = 0, hi = segs.size();
  while (lo + 1 < hi) {
    size_t m = (lo + hi) / 2;
    if (segs[m].base <= doc) lo = m; else hi = m;
  }
  return {&segs[lo], doc - segs[lo].base};
}

std::string Snapshot::source(uint32_t doc) const {
  auto [s, d] = locate(doc);
  return s->seg->source(d);
}

std::string Snapshot::id(uint32_t doc) const {
  auto [s, d] = locate(doc);
  auto o = s->seg->keywords(0).get(d);
  return o.empty() ? "" : s->seg->keywords(0).dict[o[0]];
}

uint64_t Snapshot::seq(uint32_t doc) const {
  auto [s, d] = locate(doc);
  return s->seg->seq(d);
}

Index::Index(std::shared_ptr<Directory> dir, Config create, MergePolicy policy) : dir_(std::move(dir)), policy_(policy), cfg_(std::move(create)) {
  if (policy_.factor < 2) policy_.factor = 2;
  if (cfg_.fields.empty()) cfg_.fields = {{"id", FieldType::Keyword, 0}};
  an_ = Analyzer(cfg_.analyzer);
  std::vector<std::pair<uint64_t, std::string>> commits;
  for (auto& n : dir_->list())
    if (n.rfind("commit_", 0) == 0 && n.find('.') == std::string::npos) commits.push_back({std::stoull("0" + n.substr(7)), n});
  std::sort(commits.rbegin(), commits.rend());
  std::string last_error;
  bool ok = commits.empty();
  for (auto& [g, n] : commits) {
    try {
      load(n);
      ok = true;
      break;
    } catch (const std::exception& e) {
      last_error = n + ": " + e.what();
      segs_.clear();
    }
  }
  if (!ok) throw FormatError("no readable commit (" + last_error + ")");
  skipped_ = last_error;
  publish();
}

void Index::load(const std::string& manifest) {
  Bytes b = dir_->read(manifest);
  if (b.size() < 12) throw FormatError("manifest truncated");
  Span all(b);
  if (crc32c(all.sub(0, all.n - 4)) != load32(all.sub(all.n - 4, 4), 0)) throw FormatError("manifest checksum");
  ByteReader r(all.sub(0, all.n - 4));
  if (std::memcmp(r.take(8).p, "CCIDX01\n", 8)) throw FormatError("manifest magic");
  uint64_t gen = r.varint(), nf = r.varint(), ns = r.varint();
  Config c = Config::decode(r);
  std::vector<State> segs;
  for (size_t n = r.count(3); n; n--) {
    State s;
    s.file = r.str();
    s.crc = r.u32();
    Bytes f = dir_->read(s.file);
    if (crc32c(f) != s.crc) throw FormatError("checksum of " + s.file);
    s.seg = std::make_shared<Segment>(std::move(f));
    if (r.u8()) {
      s.del_file = r.str();
      uint32_t crc = r.u32();
      Bytes d = dir_->read(s.del_file);
      if (crc32c(d) != crc) throw FormatError("checksum of " + s.del_file);
      ByteReader dr{Span(d)};
      auto dead = std::make_shared<Roaring>(Roaring::decode(dr));
      s.dead = s.shown = s.saved_dead = dead;
    }
    s.synced = true;
    segs.push_back(std::move(s));
  }
  generation_ = gen;
  next_file_ = nf;
  next_seq_ = ns;
  cfg_ = c;
  an_ = Analyzer(cfg_.analyzer);
  segs_ = std::move(segs);
}

std::string Index::next_name(const char* prefix) { return prefix + std::to_string(next_file_++); }

uint64_t Index::put(const Json& doc, std::optional<uint64_t> seq) {
  std::lock_guard lock(mu_);
  // Parse and index first, so a bad document changes nothing.
  Config c = cfg_;
  uint64_t s = seq.value_or(next_seq_);
  uint32_t n = mem_.add(doc, s, c, an_);
  cfg_ = std::move(c);
  std::string id = doc.get("id")->str;
  erase_locked(id);
  mem_ids_[id] = n;
  next_seq_ = std::max(next_seq_, s + 1);
  return s;
}

bool Index::erase(const std::string& id) {
  std::lock_guard lock(mu_);
  return erase_locked(id);
}

bool Index::erase_locked(const std::string& id) {
  bool hit = false;
  if (auto it = mem_ids_.find(id); it != mem_ids_.end()) {
    mem_dead_.add(it->second);
    mem_ids_.erase(it);
    hit = true;
  }
  for (auto& s : segs_) {
    auto p = s.seg->postings(0, id);
    if (!p) continue;
    for (uint32_t d = p->next(); d != kNoDoc; d = p->next()) {
      if (s.dead && s.dead->contains(d)) continue;
      auto r = s.dead ? std::make_shared<Roaring>(*s.dead) : std::make_shared<Roaring>();
      r->add(d);
      s.dead = r;
      hit = true;
    }
  }
  return hit;
}

void Index::flush_locked() {
  if (mem_.docs) {
    State s;
    mem_.fields.resize(cfg_.fields.size());
    Bytes f = write_segment(mem_, cfg_);
    s.file = next_name("seg_");
    s.crc = crc32c(f);
    dir_->write(s.file, f);
    s.seg = std::make_shared<Segment>(std::move(f));
    if (mem_dead_.cardinality()) s.dead = std::make_shared<Roaring>(mem_dead_);
    segs_.push_back(std::move(s));
    mem_ = {};
    mem_dead_ = {};
    mem_ids_.clear();
  }
  for (auto& s : segs_) s.shown = s.dead;
  publish();
}

void Index::flush() {
  std::lock_guard lock(mu_);
  flush_locked();
}

void Index::publish() {
  auto s = std::make_shared<Snapshot>();
  for (auto& x : segs_) {
    s->segs.push_back({x.seg, x.shown, s->max_doc});
    s->max_doc += x.seg->docs();
  }
  s->cfg = cfg_;
  s->generation = generation_;
  snap_ = s;
}

SnapshotPtr Index::snapshot() const {
  std::lock_guard lock(mu_);
  return snap_;
}

size_t Index::segments() const {
  std::lock_guard lock(mu_);
  return segs_.size();
}

// Order matters: data files are written and synced, the directory is synced so their names are durable, the manifest is
// written under a temporary name and synced, renamed, and the directory synced again. Only then are old files removed.
uint64_t Index::commit() {
  std::lock_guard lock(mu_);
  flush_locked();
  for (auto& s : segs_) {
    if (s.synced) continue;
    dir_->sync(s.file);
    s.synced = true;
  }
  ByteWriter w;
  w.raw("CCIDX01\n", 8);
  std::vector<std::string> del_names;
  std::vector<uint32_t> del_crcs;
  for (auto& s : segs_) {
    uint32_t crc = 0;
    if (s.dead) {
      ByteWriter d;
      s.dead->encode(d);
      crc = crc32c(d.out);
      if (s.dead != s.saved_dead) {
        s.del_file = next_name("del_");
        dir_->write(s.del_file, d.out);
        dir_->sync(s.del_file);
        s.saved_dead = s.dead;
      }
    }
    del_names.push_back(s.dead ? s.del_file : "");
    del_crcs.push_back(crc);
  }
  dir_->sync_dir();
  w.varint(generation_ + 1);
  w.varint(next_file_);
  w.varint(next_seq_);
  cfg_.encode(w);
  w.varint(segs_.size());
  for (size_t i = 0; i < segs_.size(); i++) {
    w.str(segs_[i].file);
    w.u32(segs_[i].crc);
    w.u8(!del_names[i].empty());
    if (!del_names[i].empty()) {
      w.str(del_names[i]);
      w.u32(del_crcs[i]);
    }
  }
  w.u32(crc32c(w.out));
  std::string name = "commit_" + std::to_string(generation_ + 1), tmp = name + ".tmp";
  dir_->write(tmp, w.out);
  dir_->sync(tmp);
  dir_->rename(tmp, name);
  dir_->sync_dir();
  generation_++;
  std::set<std::string> keep{name};
  for (size_t i = 0; i < segs_.size(); i++) { keep.insert(segs_[i].file); keep.insert(del_names[i]); }
  for (auto& n : dir_->list()) {
    bool ours = n.rfind("seg_", 0) == 0 || n.rfind("del_", 0) == 0 || n.rfind("commit_", 0) == 0;
    if (ours && !keep.count(n) && !merging_.count(n)) dir_->remove(n);
  }
  publish();
  return generation_;
}

std::optional<std::pair<size_t, size_t>> Index::pick(bool force) const {
  size_t n = segs_.size();
  if (force) {
    if (n > 1 || (n == 1 && segs_[0].shown)) return std::pair{size_t(0), n};
    return std::nullopt;
  }
  auto level = [&](const State& s) {
    size_t live = s.seg->docs() - (s.shown ? s.shown->cardinality() : 0);
    return std::log(double(std::max(live, policy_.floor_docs))) / std::log(double(policy_.factor));
  };
  // A segment that is mostly deletions is rewritten on its own.
  for (size_t i = 0; i < n; i++)
    if (segs_[i].shown && segs_[i].shown->cardinality() * 2 > segs_[i].seg->docs()) return std::pair{i, i + 1};
  // Size tiers over adjacent runs: from each start, the run extends to the last segment within 0.75 of the largest level.
  for (size_t start = 0; start < n;) {
    double top = 0;
    for (size_t i = start; i < n; i++) top = std::max(top, level(segs_[i]));
    size_t end = n;
    while (end > start + 1 && level(segs_[end - 1]) < top - 0.75) end--;
    if (end - start >= policy_.factor) return std::pair{start, start + policy_.factor};
    start = end;
  }
  return std::nullopt;
}

bool Index::merge_step(bool force) {
  std::lock_guard one(merge_mu_);
  std::vector<State> in;
  Config cfg;
  std::string file;
  {
    std::lock_guard lock(mu_);
    auto w = pick(force);
    if (!w) return false;
    in.assign(segs_.begin() + std::ptrdiff_t(w->first), segs_.begin() + std::ptrdiff_t(w->second));
    cfg = cfg_;
    file = next_name("seg_");
    merging_.insert(file);
  }
  SegmentData d;
  std::vector<U32s> maps;
  for (auto& s : in) {
    std::vector<bool> dead(s.seg->docs(), false);
    if (s.shown) {  // only what snapshots already hide may be dropped
      U32s v;
      s.shown->to_vector(v);
      for (uint32_t x : v) dead[x] = true;
    }
    maps.push_back(s.seg->append_to(d, dead, cfg));
  }
  for (auto& f : d.fields) if (!f.lengths.empty()) f.lengths.resize(d.docs, 0);
  State m;
  m.file = file;
  if (d.docs) {
    Bytes b = write_segment(d, cfg);
    m.crc = crc32c(b);
    dir_->write(m.file, b);
    m.seg = std::make_shared<Segment>(std::move(b));
  }
  std::lock_guard lock(mu_);
  merging_.erase(file);
  size_t at = 0;
  while (at < segs_.size() && segs_[at].seg != in[0].seg) at++;
  // Deletions that were not dropped are carried over, published or not.
  auto carry = [&](auto member) -> std::shared_ptr<const Roaring> {
    auto r = std::make_shared<Roaring>();
    for (size_t i = 0; i < in.size(); i++) {
      auto& now = segs_[at + i].*member;
      if (!now) continue;
      U32s v;
      now->to_vector(v);
      for (uint32_t x : v) if (maps[i][x] != kNoDoc) r->add(maps[i][x]);
    }
    return r->cardinality() ? r : nullptr;
  };
  m.dead = carry(&State::dead);
  m.shown = carry(&State::shown);
  segs_.erase(segs_.begin() + std::ptrdiff_t(at), segs_.begin() + std::ptrdiff_t(at + in.size()));
  if (d.docs) segs_.insert(segs_.begin() + std::ptrdiff_t(at), std::move(m));
  publish();
  return true;
}

void Index::merge_all() {
  flush();
  while (merge_step(true)) {}
}

std::vector<std::string> Index::check() const {
  std::vector<std::string> bad;
  if (!skipped_.empty()) bad.push_back("an older commit was opened because the newest could not be read: " + skipped_);
  auto s = snapshot();
  std::set<std::string> ids;
  for (size_t i = 0; i < s->segs.size(); i++) {
    auto& v = s->segs[i];
    try {
      v.seg->verify();
      if (v.dead) {
        U32s d;
        v.dead->to_vector(d);
        if (!d.empty() && d.back() >= v.seg->docs()) bad.push_back("segment " + std::to_string(i) + ": deletion outside the segment");
      }
      for (uint32_t d = 0; d < v.seg->docs(); d++)
        if (v.live(d) && !ids.insert(s->id(v.base + d)).second) bad.push_back("duplicate live id " + s->id(v.base + d));
    } catch (const std::exception& e) {
      bad.push_back("segment " + std::to_string(i) + ": " + e.what());
    }
  }
  return bad;
}

}  // namespace cc
