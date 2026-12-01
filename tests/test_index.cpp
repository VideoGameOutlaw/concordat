#include <algorithm>
#include <filesystem>
#include <set>
#include <thread>

#include "check.hpp"
#include "corpus.hpp"
#include "query/search.hpp"

using namespace cc;

namespace {
// id -> source of every live document.
std::map<std::string, std::string> contents(const Snapshot& s) {
  std::map<std::string, std::string> m;
  for (auto& v : s.segs)
    for (uint32_t d = 0; d < v.seg->docs(); d++)
      if (v.live(d)) m[s.id(v.base + d)] = s.source(v.base + d);
  return m;
}
Json doc(const std::string& id, const std::string& body, double n = 0) {
  Json j = Json::object();
  j.set("id", id).set("body", body).set("num", n);
  return j;
}
}  // namespace

TEST(index_against_map) {
  Rng r(21);
  for (int t = 0; t < int(scaled(40)); t++) {
    auto dir = std::make_shared<SimDirectory>();
    Config cfg;
    auto ix = std::make_unique<Index>(dir, cfg, MergePolicy{2 + r.below(3), 4});
    std::map<std::string, std::string> model, durable;
    for (int op = 0; op < 250; op++) {
      size_t k = r.below(40);
      std::string id = "d" + std::to_string(k);
      switch (r.below(12)) {
        case 0: ix->flush(); CHECK(contents(*ix->snapshot()) == model); break;
        case 1: ix->commit(); durable = model; break;
        case 2: ix->merge_step(); ix->flush(); CHECK(contents(*ix->snapshot()) == model); break;
        case 3: CHECK(ix->erase(id) == (model.erase(id) > 0)); break;
        case 4: if (r.chance(0.2)) { ix->merge_all(); CHECK(ix->segments() <= 1); } break;
        case 5:
          if (r.chance(0.3)) {  // reopen: uncommitted work is gone
            ix = std::make_unique<Index>(dir, cfg, MergePolicy{3, 4});
            model = durable;
            CHECK(contents(*ix->snapshot()) == model);
          }
          break;
        default: {
          Json j = random_doc(r, k, 20, "");
          ix->put(j);
          model[id] = j.dump();
        }
      }
    }
    ix->commit();
    CHECK(ix->check().empty());
    Index again(dir, cfg);
    CHECK(contents(*again.snapshot()) == model);
    // Insertion order survives merging: sequence numbers rise with document numbers.
    auto s = again.snapshot();
    for (uint32_t d = 1; d < s->max_doc; d++) CHECK(s->seq(d - 1) < s->seq(d));
    // Only the files of the last commit remain.
    size_t expect = 1;
    for (auto& v : s->segs) expect += 1 + (v.dead != nullptr);
    CHECK(dir->list().size() == expect);
  }
}

TEST(bad_documents_change_nothing) {
  auto dir = std::make_shared<SimDirectory>();
  Index ix(dir);
  ix.put(doc("a", "one two", 3));
  for (const char* bad : {R"([1])", R"({"body":"x"})", R"({"id":5})", R"({"id":"a","num":"text"})", R"({"id":"a","body":7})", R"({"id":"z","x y":1})", R"({"id":"z","v":[1,"a"]})",
                          R"({"id":"z","v":[]})", R"({"id":"z","g":{"lat":91,"lon":0}})", R"({"id":"z","g":{"lat":1}})", R"({"id":"z","body":"a","body":"b"})", R"({"id":"","body":"a"})",
                          R"({"id":"z","new":1,"body":4})", R"({"id":"z","t":"a\u0000b"})"})
    CHECK_THROWS(ix.put(Json::parse(bad)), IndexError);
  ix.flush();
  CHECK(contents(*ix.snapshot()).size() == 1);
  CHECK(ix.config().field("new") < 0);
  ix.put(Json::parse(R"({"id":"b","v":[1,2,3]})"));
  CHECK_THROWS(ix.put(Json::parse(R"({"id":"c","v":[1,2]})")), IndexError);
}

TEST(postings_skip_and_positions) {
  Rng r(22);
  Config cfg;
  cfg.analyzer.stem = AnalyzerConfig::None;
  cfg.fields = {{"id", FieldType::Keyword, 0}, {"body", FieldType::Text, 0}};
  SegmentData d;
  Analyzer an(cfg.analyzer);
  std::map<std::string, std::map<uint32_t, std::vector<uint32_t>>> model;
  for (uint32_t n = 0; n < 5000; n++) {
    std::string b;
    uint32_t len = uint32_t(1 + r.below(8));
    for (uint32_t k = 0; k < len; k++) {
      std::string w = r.chance(0.5) ? "common" : r.chance(0.1) ? "rare" : "w" + std::to_string(r.below(50));
      b += (k ? " " : "") + w;
      model[w][n].push_back(k);
    }
    d.add(doc("d" + std::to_string(n), b), n, cfg, an);
  }
  Segment seg(write_segment(d, cfg));
  seg.verify();
  for (auto& [w, m] : model) {
    Postings p = *seg.postings(1, w);
    CHECK(p.df == m.size());
    auto it = m.begin();
    for (uint32_t x = p.next(); x != kNoDoc; x = p.next(), ++it) {
      CHECK(it != m.end() && x == it->first && p.freq() == it->second.size());
      size_t n;
      const Pos* q = p.positions(n);
      for (size_t i = 0; i < n; i++) CHECK(q[i].pos == it->second[i]);
    }
    CHECK(it == m.end());
    for (int t = 0; t < 30; t++) {  // random advances and block bounds
      Postings a = *seg.postings(1, w);
      uint32_t at = 0;
      for (int s = 0; s < 40; s++) {
        uint32_t target = at + uint32_t(r.below(s % 5 ? 60 : 2000));
        a.shallow(target);
        uint32_t end = a.block_last();
        Impacts im = a.block_impacts();
        uint32_t got = a.advance(target);
        auto lb = m.lower_bound(target);
        CHECK(got == (lb == m.end() ? kNoDoc : lb->first));
        if (got == kNoDoc) break;
        if (got <= end) {
          bool dom = false;
          for (auto& i : im) dom |= i.freq >= a.freq() && i.len <= seg.length(1, got);
          CHECK(dom);
        }
        CHECK(got <= end);
        at = got + 1;
        if (r.chance(0.3)) { uint32_t nx = a.next(); auto u = m.upper_bound(got); CHECK(nx == (u == m.end() ? kNoDoc : u->first)); if (nx == kNoDoc) break; at = nx + 1; }
      }
    }
  }
  // The block table really is used: reaching the end of a long list decodes few blocks.
  Postings p = *seg.postings(1, "common");
  p.next();
  p.advance(4990);
  CHECK(p.blocks() > 20 && p.blocks_decoded <= 2);
}

TEST(impacts_dominate) {
  Rng r(23);
  for (int t = 0; t < 2000; t++) {
    Impacts all;
    for (size_t n = 1 + r.below(130); n; n--) all.push_back({uint32_t(1 + r.below(20)), uint32_t(1 + r.below(200))});
    Impacts p = pareto(all);
    CHECK(p.size() <= 8);
    for (auto& x : all) CHECK(std::any_of(p.begin(), p.end(), [&](auto& y) { return y.freq >= x.freq && y.len <= x.len; }));
    for (size_t i = 1; i < p.size(); i++) CHECK(p[i].freq > p[i - 1].freq && p[i].len > p[i - 1].len);
  }
}

// A crash at every storage operation of a scripted history, several times over with different losses.
TEST(crash_at_every_operation) {
  Rng r(24);
  long crashes = 0;
  for (int script = 0; script < int(scaled(12)); script++) {
    uint64_t seed = r.next();
    long ops = 0;
    for (long at = -1; at < ops; at++) {
      for (int variant = 0; variant < (at < 0 ? 1 : 4); variant++) {
        auto dir = std::make_shared<SimDirectory>();
        dir->crash_at = at;
        std::map<std::string, std::string> model, committed, pending;
        bool in_commit = false;
        Rng s(seed);
        try {
          Index ix(dir, {}, MergePolicy{2, 2});
          for (int round = 0; round < 5; round++) {
            for (size_t n = 1 + s.below(8); n; n--) {
              size_t k = s.below(12);
              if (s.chance(0.2)) { ix.erase("d" + std::to_string(k)); model.erase("d" + std::to_string(k)); continue; }
              Json j = doc("d" + std::to_string(k), random_word(s, 20) + " " + random_word(s, 20), double(round));
              ix.put(j);
              model["d" + std::to_string(k)] = j.dump();
            }
            if (s.chance(0.5)) { ix.flush(); ix.merge_step(); }
            pending = model;
            in_commit = true;
            ix.commit();
            committed = pending;
            in_commit = false;
          }
          ops = dir->ops;
        } catch (const SimCrash&) {
          crashes++;
          auto disk = dir->after_crash(r);
          Index back(disk, {}, MergePolicy{2, 2});
          auto got = contents(*back.snapshot());
          CHECK_MSG(got == committed || (in_commit && got == pending), "script " + std::to_string(script) + " op " + std::to_string(at));
          CHECK(back.check().empty());
          // The recovered index keeps working.
          back.put(doc("new", "after the storm"));
          back.commit();
          Index third(disk);
          got["new"] = doc("new", "after the storm").dump();
          CHECK(contents(*third.snapshot()) == got);
        }
      }
    }
  }
  std::printf("       %ld simulated crashes\n", crashes);
  CHECK(crashes > 100);
}

TEST(corruption_is_detected) {
  Rng r(25);
  CorpusOptions o;
  o.docs = 60;
  o.trigrams = o.fm = true;
  auto dir = std::make_shared<SimDirectory>();
  auto ix = random_index(r, o, dir);
  ix->commit();
  auto before = contents(*ix->snapshot());
  long found = 0;
  for (auto& name : dir->list()) {
    Bytes good = dir->read(name);
    for (int t = 0; t < 120; t++) {
      Bytes bad = good;
      if (t % 4 == 0) bad.resize(r.below(bad.size()));
      else bad[r.below(bad.size())] ^= uint8_t(1 + r.below(255));
      dir->write(name, bad);
      try { Index x(dir); CHECK_MSG(false, "accepted a damaged " + name); } catch (const FormatError&) { found++; }
    }
    dir->write(name, good);
  }
  CHECK(found > 100);
  Index fine(dir);
  CHECK(contents(*fine.snapshot()) == before);
}

namespace {
// Damages one section and recomputes every checksum, so only the structural checks stand in the way.
Bytes damage(const Bytes& good, Rng& r) {
  Bytes b = good;
  Span all(b);
  ByteReader tail(all, all.n - 16);
  tail.u32();
  uint32_t fl = tail.u32();
  size_t fs = all.n - 16 - fl;
  struct Sec { std::string n; size_t off, len; };
  std::vector<Sec> secs;
  {
    ByteReader f(all.sub(fs, fl));
    for (size_t n = f.count(7); n; n--) { Sec s; s.n = f.str(); s.off = size_t(f.varint()); s.len = size_t(f.varint()); f.u32(); secs.push_back(s); }
  }
  Sec& hit = secs[r.below(secs.size())];
  for (size_t e = 1 + r.below(4); e && hit.len; e--) {
    size_t at = hit.off + (r.chance(0.5) ? r.below(std::min<size_t>(hit.len, 40)) : r.below(hit.len));
    b[at] = r.chance(0.5) ? uint8_t(r.below(256)) : uint8_t(b[at] ^ (1u << r.below(8)));
  }
  if (r.chance(0.15)) hit.len = r.below(hit.len + 1);
  ByteWriter foot;
  foot.varint(secs.size());
  for (auto& s : secs) { foot.str(s.n); foot.varint(s.off); foot.varint(s.len); foot.u32(crc32c(Span(b).sub(s.off, s.len))); }
  b.resize(fs);
  ByteWriter out;
  out.raw(b);
  out.raw(foot.out);
  out.u32(crc32c(foot.out));
  out.u32(uint32_t(foot.size()));
  out.raw("\nCCEND01", 8);
  return out.out;
}
}  // namespace

TEST(resealed_corruption_never_crashes) {
  Rng r(26);
  long rejected = 0, survived = 0;
  for (int corpus = 0; corpus < 3; corpus++) {
    CorpusOptions o;
    o.docs = corpus == 2 ? 400 : 60;
    o.flush_every = 0;
    o.erase = o.merges = 0;
    o.trigrams = corpus == 1;
    o.fm = corpus == 1;
    auto ix = random_index(r, o);
    auto snap = ix->snapshot();
    Bytes good = snap->segs[0].seg->file();
    std::vector<QPtr> qs;
    for (int k = 0; k < 40; k++) qs.push_back(parse_query(random_query(r, o.vocab, 2), snap->cfg));
    for (long t = 0; t < scaled(1200); t++) {
      try {
        auto s = std::make_shared<Snapshot>();
        auto seg = std::make_shared<Segment>(damage(good, r));
        s->cfg = snap->cfg;
        s->segs.push_back({seg, nullptr, 0});
        s->max_doc = seg->docs();
        bool clean = true;
        try { seg->verify(); } catch (const FormatError&) { clean = false; } catch (const JsonError&) { clean = false; }
        for (int k = 0; k < 4; k++) {
          try { Searcher(s).search(qs[r.below(qs.size())], 10); } catch (const FormatError&) { clean = false; } catch (const JsonError&) { clean = false; } catch (const IndexError&) { clean = false; }
        }
        (clean ? survived : rejected)++;
      } catch (const FormatError&) {
        rejected++;
      }
      checks_run++;
    }
  }
  std::printf("       %ld damaged segments: %ld rejected, %ld harmless or undetectable without checksums\n", rejected + survived, rejected, survived);
  CHECK(rejected > survived);
}

TEST(readers_during_merges_see_snapshots) {
  auto dir = std::make_shared<FsDirectory>(test_dir("merge"));
  Config cfg;
  cfg.analyzer.stem = AnalyzerConfig::None;
  Index ix(dir, cfg, MergePolicy{2, 8});
  // Every document carries its round in a term; each round rewrites all of them and refreshes once, so any snapshot must
  // hold exactly one round.
  const int n = 30, rounds = int(scaled(800));
  for (int k = 0; k < n; k++) ix.put(doc("d" + std::to_string(k), "alpha r0", 0));
  ix.flush();
  std::atomic<bool> stop{false};
  std::atomic<long> reads{0}, bad{0}, merges{0};
  auto reader = [&](uint64_t) {
    while (!stop) {
      auto s = ix.snapshot();
      Searcher q(s);
      auto h = q.search(parse_query("body:alpha", s->cfg), 100);
      std::set<std::string> seen;
      for (auto& x : h) seen.insert(s->source(x.doc).substr(s->source(x.doc).find("alpha")));
      std::set<std::string> ids;
      for (auto& x : h) ids.insert(s->id(x.doc));
      if (h.size() != size_t(n) || ids.size() != size_t(n) || seen.size() != 1) bad++;
      reads++;
    }
  };
  std::vector<std::thread> t;
  t.emplace_back(reader, 1);
  t.emplace_back(reader, 2);
  t.emplace_back([&] { while (!stop) { if (ix.merge_step()) merges++; else std::this_thread::yield(); } });
  for (int round = 1; round <= rounds; round++) {
    // put() is invisible until flush(), but deletions of older copies are applied to segments; batch them in one go.
    std::vector<Json> batch;
    for (int k = 0; k < n; k++) batch.push_back(doc("d" + std::to_string(k), "alpha r" + std::to_string(round), round));
    for (auto& j : batch) ix.put(j);
    ix.flush();
    if (round % 50 == 0) ix.commit();
  }
  while (reads < 200) std::this_thread::yield();
  stop = true;
  for (auto& x : t) x.join();
  CHECK_MSG(bad == 0, std::to_string(bad.load()) + " torn reads of " + std::to_string(reads.load()));
  std::printf("       %ld reads, %ld merges\n", reads.load(), merges.load());
  CHECK(reads > 10 && merges > 0);
  ix.commit();
  CHECK(ix.check().empty());
}

TEST(file_system_round_trip) {
  std::string p = test_dir("fs");
  Rng r(27);
  std::map<std::string, std::string> m;
  {
    CorpusOptions o;
    auto ix = random_index(r, o, std::make_shared<FsDirectory>(p));
    ix->commit();
    m = contents(*ix->snapshot());
  }
  Index again(std::make_shared<FsDirectory>(p, false));
  CHECK(contents(*again.snapshot()) == m);
  CHECK(again.check().empty());
  CHECK_THROWS(FsDirectory(p + "/missing", false), IoError);
  std::filesystem::remove_all(p);
}
