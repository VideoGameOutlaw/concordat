// Measures this machine; prints Markdown rows. Usage: concordat_bench [documents]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "core/generate.hpp"
#include "core/rng.hpp"
#include "query/search.hpp"

using namespace cc;

namespace {
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

double pct(std::vector<double> v, double p) {
  std::sort(v.begin(), v.end());
  return v.empty() ? 0 : v[std::min(v.size() - 1, size_t(p * double(v.size())))];
}

// log2 of the number of df-subsets of N documents: what any code for an arbitrary posting set must spend on average.
double set_bits(double n, double k) { return (std::lgamma(n + 1) - std::lgamma(k + 1) - std::lgamma(n - k + 1)) / std::log(2.0); }
}  // namespace

int main(int argc, char** argv) {
  size_t n = argc > 1 ? size_t(std::atol(argv[1])) : 20000;
  auto lib = generate_library({n, 3, 0, 60, false});
  std::vector<std::string> lines;
  size_t raw = 0;
  for (auto& d : lib) { lines.push_back(d.dump()); raw += lines.back().size(); }
  double t = now();
  Index ix(std::make_shared<SimDirectory>(), {}, MergePolicy{1000, 1000});
  for (size_t i = 0; i < n; i++) {
    ix.put(Json::parse(lines[i]));
    if (i % 5000 == 4999) ix.flush();
  }
  ix.commit();
  double build = now() - t;
  size_t parts = ix.segments();
  t = now();
  ix.merge_all();
  ix.commit();
  double merge = now() - t;
  auto snap = ix.snapshot();
  auto& seg = *snap->segs[0].seg;
  std::printf("| %zu documents, %.1f MB of JSON | |\n|---|---|\n", n, double(raw) / 1e6);
  std::printf("| index and commit, one thread | %.0f documents/s, %.1f MB/s |\n", double(n) / build, double(raw) / 1e6 / build);
  std::printf("| merge of %zu segments into one | %.2f s |\n", parts, merge);
  std::printf("| index size | %.1f MB (%.2f of the JSON) |\n", double(seg.file().size()) / 1e6, double(seg.file().size()) / double(raw));
  for (auto& [name, sz] : seg.section_sizes())
    if (name == "src") std::printf("| stored documents | %.1f MB, %.2f of the JSON |\n", double(sz) / 1e6, double(sz) / double(raw));

  // Posting codecs against the entropy of the sets they store.
  int body = seg.field("body");
  size_t bits[6] = {}, postings = 0, hist[3] = {};
  double bound = 0, gap_entropy = 0;
  std::map<uint32_t, size_t> gaps;
  std::vector<std::pair<uint32_t, std::string>> terms;
  seg.terms(size_t(body)).each([&](const std::string& w, uint64_t off) {
    Postings p = seg.postings_at(size_t(body), off);
    terms.push_back({p.df, w});
    U32s docs;
    for (uint32_t d = p.next(); d != kNoDoc; d = p.next()) docs.push_back(d);
    if (docs.size() < 128) return true;
    postings += docs.size();
    bound += set_bits(double(n), double(docs.size()));
    for (size_t i = 0; i < docs.size(); i += 128) {
      U32s g;
      for (size_t k = i; k < std::min(docs.size(), i + 128); k++) { g.push_back(docs[k] - (k ? docs[k - 1] + 1 : 0)); gaps[g.back()]++; }
      for (auto c : {BlockCodec::Varint, BlockCodec::Packed, BlockCodec::PFor}) { ByteWriter w2; encode_block_as(w2, g, c); bits[size_t(c)] += w2.size() * 8; }
      ByteWriter w2;
      hist[size_t(encode_block(w2, g))]++;
    }
    ByteWriter ef, pef, ro;
    EliasFano::encode(ef, docs, uint32_t(n));
    PartitionedEF::encode(pef, docs);
    Roaring::of(docs).encode(ro);
    bits[3] += ef.size() * 8;
    bits[4] += pef.size() * 8;
    bits[5] += ro.size() * 8;
    return true;
  });
  double total = 0;
  for (auto& [g, c] : gaps) total += double(c);
  for (auto& [g, c] : gaps) gap_entropy -= double(c) * std::log2(double(c) / total);
  std::printf("\n| document lists with df >= 128 (%zu postings) | bits per posting |\n|---|---|\n", postings);
  std::printf("| set bound, log2 C(N, df) | %.2f |\n| order-0 entropy of all gaps | %.2f |\n", bound / double(postings), gap_entropy / double(postings));
  const char* names[] = {"varint", "bit packing (128)", "PForDelta (128)", "Elias-Fano", "partitioned Elias-Fano", "Roaring"};
  for (int i = 0; i < 6; i++) std::printf("| %s | %.2f |\n", names[i], double(bits[i]) / double(postings));
  std::printf("| blocks stored as varint / packed / PFor | %zu / %zu / %zu |\n", hist[0], hist[1], hist[2]);

  // Query latency.
  std::sort(terms.rbegin(), terms.rend());
  Rng r(9);
  auto pick = [&](size_t hi) { return terms[size_t(r.below(std::min(hi, terms.size())))].second; };
  struct Set { const char* name; std::vector<std::string> q; };
  std::vector<Set> sets{{"2 common words", {}}, {"5 mixed words", {}}, {"conjunction of 2", {}}, {"phrase of 2", {}}};
  for (int i = 0; i < 200; i++) {
    sets[0].q.push_back("body:" + pick(60) + " body:" + pick(60));
    std::string five;
    for (int k = 0; k < 5; k++) five += " body:" + pick(k < 2 ? 40 : 2000);
    sets[1].q.push_back(five);
    sets[2].q.push_back("body:" + pick(60) + " AND body:" + pick(300));
    sets[3].q.push_back("body:\"" + pick(60) + " " + pick(60) + "\"");
  }
  std::printf("\n| top 10, microseconds (p50 / p95 / p99), documents scored | exhaustive | taat | maxscore | wand | bmw |\n|---|---|---|---|---|---|\n");
  for (auto& s : sets) {
    std::printf("| %s |", s.name);
    for (int a = 0; a < 5; a++) {
      SearchOptions o;
      o.algo = Algo(a);
      std::vector<double> us;
      size_t scored = 0;
      for (int rep = 0; rep < 3; rep++)
        for (auto& text : s.q) {
          QPtr q = parse_query(text, snap->cfg);
          SearchStats st;
          double b = now();
          Searcher(snap, o).search(q, 10, &st);
          us.push_back((now() - b) * 1e6);
          scored += st.scored;
        }
      std::printf(" %.0f / %.0f / %.0f, %zu |", pct(us, 0.5), pct(us, 0.95), pct(us, 0.99), scored / us.size());
    }
    std::printf("\n");
  }
  return 0;
}
