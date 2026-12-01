// The page's engine against definitions and, when CONCORDAT points at the C++ program, against the C++ engine.
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import test from "node:test";
import { Fst, intersect, Levenshtein } from "../src/engine/fst.ts";
import { Hnsw } from "../src/engine/hnsw.ts";
import { Catalogue, MODELS, osa, parse, QueryError, type Doc } from "../src/engine/index.ts";
import { makeLibrary } from "../src/engine/library.ts";
import { Rng } from "../src/engine/rng.ts";
import { Segments } from "../src/engine/segments.ts";
import { stem } from "../src/engine/text.ts";
import { blockMaxWand, lists } from "../src/engine/wand.ts";

const EXE = process.env.CONCORDAT ?? "";
const cpp = EXE !== "" && existsSync(EXE);
const run = (...args: string[]): Record<string, any>[] => execFileSync(EXE, args, { encoding: "utf8", maxBuffer: 1 << 28 }).trim().split("\n").map((l) => JSON.parse(l));

function lev(a: string, b: string): number {
  const r = [...Array(b.length + 1).keys()];
  for (let i = 1; i <= a.length; i++) {
    let d = r[0];
    r[0] = i;
    for (let j = 1; j <= b.length; j++) { const t = r[j]; r[j] = Math.min(r[j] + 1, r[j - 1] + 1, d + (a[i - 1] === b[j - 1] ? 0 : 1)); d = t; }
  }
  return r[b.length];
}

test("block-max wand returns the exhaustive top k", () => {
  const c = new Catalogue(makeLibrary(500, 4)), r = new Rng(1), vocab = [...c.field("body").terms.keys()];
  let scored = 0, all = 0;
  for (let t = 0; t < 400; t++) {
    const terms = Array.from({ length: 1 + r.below(5) }, () => ({ field: "body", term: vocab[r.below(t % 2 ? 60 : vocab.length)] }));
    const ls = lists(c, terms, MODELS[r.below(6)]), k = 1 + r.below(15);
    const sum = new Map<number, number>();
    for (const l of ls) l.docs.forEach((d, i) => sum.set(d, (sum.get(d) ?? 0) + l.scores[i]));
    const want = [...sum].map(([doc, score]) => ({ doc, score })).sort((a, b) => b.score - a.score || a.doc - b.doc).slice(0, k);
    for (const blocks of [true, false]) {
      const got = blockMaxWand(ls, k, blocks);
      assert.deepEqual(got.hits, want);
      if (blocks) scored += got.scored;
    }
    all += sum.size;
  }
  assert.ok(scored < all * 0.6, `${scored} of ${all}`);
});

test("transducer maps, is minimal, and intersects like brute force", () => {
  const r = new Rng(2);
  for (let t = 0; t < 120; t++) {
    const m = new Map<string, number>();
    for (let n = 1 + r.below(50); n; n--) m.set(Array.from({ length: 1 + r.below(6) }, () => "abc"[r.below(3)]).join(""), r.below(40));
    const entries = [...m].sort((a, b) => (a[0] < b[0] ? -1 : 1));
    const f = new Fst(entries);
    for (const [k, v] of entries) assert.equal(f.get(k), v);
    assert.equal(f.get("zz"), undefined);
    // Minimal: no two states have the same residual function.
    const residual = (id: number): string => JSON.stringify([f.nodes[id].final, f.nodes[id].finalOut, f.nodes[id].arcs.map((a) => [a.label, a.out, residual(a.to)])]);
    assert.equal(new Set(f.nodes.map((n) => residual(n.id))).size, f.nodes.length);
    const word = Array.from({ length: r.below(6) }, () => "abcd"[r.below(4)]).join(""), k = r.below(3);
    const got = intersect(f, new Levenshtein(word, k)).matches.map((x) => [x.word, x.distance, x.weight]).sort();
    const want = entries.filter(([w]) => lev(word, w) <= k).map(([w, v]) => [w, lev(word, w), v]).sort();
    assert.deepEqual(got, want);
  }
});

test("hnsw finds near neighbours", () => {
  const r = new Rng(3), g = new Hnsw(4, 24, 9);
  for (let i = 0; i < 300; i++) g.add([r.unit(), r.unit()]);
  let hit = 0;
  for (let q = 0; q < 200; q++) {
    const p: [number, number] = [r.unit(), r.unit()], want = g.exact(p, 5).map((x) => x.id), got = g.search(p, 5, 16);
    hit += want.filter((x) => got.result.some((y) => y.id === x)).length;
    assert.ok(got.log.length < 250);
  }
  assert.ok(hit / 1000 > 0.97, `recall ${hit / 1000}`);
});

test("segments keep every live document in order", () => {
  const r = new Rng(4);
  for (let t = 0; t < 30; t++) {
    const s = new Segments(2 + r.below(4), 4), model = new Set<number>();
    for (let op = 0; op < 200; op++) {
      const x = r.below(5);
      if (x < 2) { const n = 1 + r.below(6), from = s.nextDoc; s.add(n); for (let i = 0; i < n; i++) model.add(from + i); }
      else if (x === 2) s.flush();
      else if (x === 3) { const d = r.below(s.nextDoc + 1); assert.equal(s.erase(d), model.delete(d)); }
      else while (s.merge()) { /* settle */ }
      assert.deepEqual(s.live(), [...model]);
    }
    s.flush();
    while (s.merge()) { /* settle */ }
    assert.ok(s.list.length < 6 * s.factor);
  }
});

test("query errors carry positions", () => {
  for (const [q, pos] of [["", 0], ["(a b", 4], ['"abc', 0], ["a AND", 5], ["zz:x", 0], ["year:x", 5], ["a )", 2], ["OR a", 2]] as [string, number][])
    assert.throws(() => parse(q), (e: unknown) => { assert.ok(e instanceof QueryError); assert.equal(e.pos, pos, q); return true; });
  assert.equal(osa("ab", "ba"), 1);
});

test("the page library is usable", () => {
  const c = new Catalogue(makeLibrary(600, 11));
  for (const q of ["storm tide harbour", '"the tower" clock', "+rivr~1 -flood", "comp* AND survey", "subject:stars year:[1900 TO 1950]", "pendulum clock tower"]) assert.ok(c.search(parse(q), "bm25", 10).total > 3, q);
  for (const w of ["storm", "clock", "the", "comet"]) assert.ok(c.field("body").terms.has(stem(w)), w);
  const hit = c.search(parse("storm tide"), "bm25", 1).hits[0], parts = c.explain(parse("storm tide"), "bm25", hit.doc);
  assert.ok(Math.abs(parts.reduce((a, p) => a + p.value, 0) - hit.score) < 1e-12);
});

test("ranking agrees with the C++ engine", { skip: cpp ? false : "set CONCORDAT to the built program" }, () => {
  const dir = mkdtempSync(join(tmpdir(), "concordat-"));
  try {
    const raw = run("generate", "--docs", "700", "--seed", "6", "--dim", "0"), file = join(dir, "lib.jsonl");
    writeFileSync(file, raw.map((d) => JSON.stringify(d)).join("\n") + "\n");
    run("index", join(dir, "ix"), file, "--flush-every", "200");
    const c = new Catalogue(raw as unknown as Doc[]), r = new Rng(8), words = [...new Set(raw.flatMap((d) => String(d.body).toLowerCase().match(/[a-z]+/g) ?? []))];
    for (let i = 0; i < words.length; i += 200) {
      const toks = run("analyze", words.slice(i, i + 200).join(" ")).slice(0, -1);
      for (const t of toks) assert.equal(stem(t.term), t.porter, t.term);
    }
    const w = (): string => words[r.below(r.unit() < 0.6 ? 80 : words.length)];
    const queries: string[] = [];
    for (let i = 0; i < 160; i++) {
      const kind = r.below(9);
      queries.push(kind === 0 ? w() : kind === 1 ? `${w()} ${w()} ${w()}` : kind === 2 ? `+${w()} ${w()} -${w()}` : kind === 3 ? `"${w()} ${w()}"` : kind === 4 ? `${w()} AND ${w()}` : kind === 5 ? `${w().slice(0, 2)}* ${w()}`
        : kind === 6 ? `${w()}~1 title:${w()}` : kind === 7 ? `+subject:tides ${w()}` : `(${w()} OR ${w()}) AND year:[1800 TO 1900]`);
    }
    const batch = join(dir, "q.txt");
    writeFileSync(batch, queries.join("\n") + "\n");
    let hits = 0;
    for (const m of MODELS) {
      const out = run("search", join(dir, "ix"), "--batch", batch, "--k", "10", "--model", m);
      let at = 0;
      for (const q of queries) {
        const got: Record<string, any>[] = [];
        while (out[at].query === undefined) got.push(out[at++]);
        const sum = out[at++], mine = c.search(parse(q), m, 1000);
        assert.equal(mine.total, sum.total, q);
        const by = new Map(mine.hits.map((x) => [c.docs[x.doc].id, x.score]));
        got.forEach((g, i) => {
          hits++;
          assert.ok(Math.abs(g.score - mine.hits[i].score) < 1e-9 * (1 + g.score), `${m} ${q} rank ${i}: ${g.score} vs ${mine.hits[i].score}`);
          assert.ok(Math.abs(g.score - by.get(g.id)!) < 1e-9 * (1 + g.score), `${m} ${q} ${g.id}`);
        });
      }
    }
    assert.ok(hits > 3000, String(hits));
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
