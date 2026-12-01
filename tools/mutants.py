#!/usr/bin/env python3
"""Planted-bug run: each mutant changes one line of the engine; the tests must notice.

usage: mutants.py BUILD_DIR     (a directory already built by build.sh; it supplies the unchanged object files)
Environment: CXX, CXXFLAGS, LDFLAGS as for build.sh.
"""
import os
import platform
import shlex
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MUTANTS = [
    # file, original, replacement, tests that must fail
    ("src/core/codecs.cpp", "out[i] |= uint32_t(hi << b);", "out[i] += uint32_t(hi);", "block_codecs"),
    ("src/core/codecs.cpp", "if (b.key < v >> 16) n += b.count;", "if (b.key <= v >> 16) n += b.count;", "roaring"),
    ("src/fst/fst.cpp", "if (n.final) n.final_out += rest;", "if (n.final) n.final_out += 0;", "fst_against_map"),
    ("src/fst/fst.cpp", "if (it != registry_.end()) return it->second;", "if (it != registry_.end() && n.arcs.size() > 1) return it->second;", "fst_against_map"),
    ("src/fst/automata.cpp", "old[i - 1] + (p_[i - 1] == c ? 0 : 1)", "old[i - 1] + 1", "levenshtein"),
    ("src/fst/automata.cpp", "if (a.op == GramQuery::All || b.op == GramQuery::All) return all();",
     "if (a.op == GramQuery::All) return b;\n  if (b.op == GramQuery::All) return a;", "trigram_plan"),
    ("src/succinct/fm.cpp", "steps;\n    auto it", "steps + 1;\n    auto it", "fm_index"),
    ("src/succinct/bkd.cpp", "b[d][1] <= q[d][1];", "b[d][1] <= q[d][1] + 1;", "bkd"),
    ("src/index/segment_data.cpp", "Impact{o[i + 1].freq, o[i].len}", "Impact{o[i].freq, o[i].len}", "impacts"),
    ("src/index/postings.cpp", "while (from < blocks_ && last(from) < target) from++;", "while (from + 1 < blocks_ && last(from + 1) < target) from++;", "postings_skip"),
    ("src/query/search.cpp", "if (p + 1 < n) to = std::min(to, s[ord[p + 1]]->doc);", "", "rank_safe"),
    ("src/query/search.cpp", "if (cannot_enter(part + pre[i], top.threshold())) {", "if (cannot_enter(part, top.threshold())) {", "rank_safe"),
    ("src/query/search.cpp", "return bound * (1 + 1e-9) <= threshold;", "return bound * 0.9 <= threshold;", "rank_safe"),
    ("src/query/matching.cpp", "for (int64_t w = a0 - slop; w <= a0; w++)", "for (int64_t w = a0; w <= a0; w++)", "oracle"),
    ("src/query/matching.cpp", "if (s.first < c[1]) continue;", "if (s.first <= c[1]) continue;", "oracle"),
    ("src/query/scorers.cpp", "if (!q.inc_lo) lo++;", "", "oracle"),
    ("src/index/index.cpp", "  dir_->sync(tmp);\n", "", "crash_at"),
    ("src/index/index.cpp", "    dir_->sync(s.file);\n", "", "crash_at"),
    ("src/index/index.cpp", "x.shown, s->max_doc", "x.dead, s->max_doc", "readers_during"),
    ("src/index/index.cpp", "m.dead = carry(&State::dead);", "m.dead = carry(&State::shown);", "index_against_map"),
    ("src/query/facets.cpp", "std::countl_zero(rest) + 1", "std::countl_zero(rest)", "hyperloglog"),
    ("src/rank/learn.cpp", "l.hess[j] += w * rho * (1 - rho);", "l.hess[j] += w * rho;", "lambdamart"),
    ("src/rank/topics.cpp", "(topic_total[t] + beta * double(words));\n      double u", "(topic_total[t] + beta);\n      double u", "lda"),
    ("src/query/scorers.cpp", "if (slop) return first;\n", "", "oracle"),
    ("src/rank/neardup.cpp", "if (h[j] <= h[m]) m = j;", "if (h[j] <= h[m] && j < i + 1) m = j;", "near_dup"),
    ("src/dist/cluster.cpp", "Searcher in(v.shard[s], o, v.shard);", "Searcher in(v.shard[s], o);", "sharded"),
]


def main():
    build = os.path.abspath(sys.argv[1])
    cxx = os.environ.get("CXX", "c++")
    flags = ["-std=c++20", *shlex.split(os.environ.get("CXXFLAGS", "-O2")), "-ffp-contract=off", "-Isrc", "-Itests", "-pthread"]
    ld = shlex.split(os.environ.get("LDFLAGS", "-Wl,-adhoc_codesign" if platform.system() == "Darwin" else ""))
    objects = [os.path.join(build, f) for f in sorted(os.listdir(build)) if f.endswith(".o") and (f.startswith("src_") or f.startswith("tests_"))]
    survivors = ran = 0
    with tempfile.TemporaryDirectory() as tmp:
        for k, (path, old, new, test) in enumerate(MUTANTS):
            text = open(os.path.join(ROOT, path)).read()
            if text.count(old) != 1:
                raise SystemExit("mutant %d: %r occurs %d times in %s" % (k, old, text.count(old), path))
            src, obj, exe = (os.path.join(tmp, "m%d%s" % (k, e)) for e in (".cpp", ".o", ""))
            with open(src, "w") as f:
                f.write(text.replace(old, new))
            subprocess.run([cxx, *flags, "-c", src, "-o", obj], cwd=ROOT, check=True)
            mine = os.path.join(build, path.replace("/", "_").replace(".cpp", ".o"))
            subprocess.run([cxx, *flags, *[obj if o == mine else o for o in objects], "-o", exe, *ld], cwd=ROOT, check=True)
            env = dict(os.environ, CONCORDAT_SCALE=os.environ.get("CONCORDAT_SCALE", "30"))
            try:
                p = subprocess.run([exe, test], cwd=tmp, env=env, capture_output=True, text=True, timeout=240)
                caught = p.returncode != 0
            except subprocess.TimeoutExpired:
                caught = True
            ran += 1
            survivors += not caught
            print("%-8s %s: %s" % ("caught" if caught else "SURVIVED", path, old.strip().split("\n")[0][:80]), flush=True)
            for f in (src, obj, exe):
                os.unlink(f)
    print("%d planted bugs, %d caught, %d survived" % (ran, ran - survivors, survivors))
    return 1 if survivors else 0


if __name__ == "__main__":
    sys.exit(main())
