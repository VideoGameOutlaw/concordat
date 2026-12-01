// The page's own small engine: positional index, query language, ranking models, explanation, highlighting, facets.
import { analyze, normalize, type Token } from "./text.ts";

export interface Doc {
  id: string;
  title: string;
  body: string;
  subject: string[];
  author: string[];
  shelf: string[];
  year: number;
}
export interface Posting {
  doc: number;
  positions: number[];
}
export interface FieldIndex {
  name: string;
  terms: Map<string, Posting[]>;
  lengths: number[];
  total: number;
  withLength: number;
}
export interface TermStats {
  docs: number;
  df: number;
  cf: number;
  total: number;
  avg: number;
}
export const MODELS = ["bm25", "tfidf", "dirichlet", "jm", "inl2", "pl2"] as const;
export type Model = (typeof MODELS)[number];

export function score(model: Model, s: TermStats, tf: number, len: number): number {
  if (tf <= 0) return 0;
  const p = (s.cf + 1) / (s.total + 1);
  let v = 0;
  if (model === "bm25") {
    const idf = Math.log(1 + (s.docs - s.df + 0.5) / (s.df + 0.5));
    v = idf * ((tf * 2.2) / (tf + 1.2 * (1 - 0.75 + (0.75 * len) / s.avg)));
  } else if (model === "tfidf") {
    const idf = Math.log((s.docs + 1) / (s.df + 1)) + 1;
    v = ((1 + Math.log(tf)) * idf * idf) / Math.sqrt(Math.max(1, len));
  } else if (model === "dirichlet") {
    v = Math.log(1 + tf / (1000 * p)) + Math.log(1000 / (len + 1000));
  } else if (model === "jm") {
    v = Math.log(1 + ((0.6 / 0.4) * (tf / Math.max(1, len))) / p);
  } else {
    const tfn = tf * Math.log2(1 + s.avg / Math.max(1, len));
    if (model === "inl2") v = Math.log2((s.docs + 1) / (s.df + 0.5)) * (tfn / (tfn + 1));
    else {
      const l = s.cf / Math.max(1, s.docs);
      v = (tfn * Math.log2(tfn / l) + (l + 1 / (12 * tfn) - tfn) * Math.LOG2E + 0.5 * Math.log2(2 * Math.PI * tfn)) / (tfn + 1);
    }
  }
  return v > 0 ? v : 0;
}

export type Node =
  | { kind: "term"; field: string; term: string }
  | { kind: "prefix"; field: string; term: string }
  | { kind: "fuzzy"; field: string; term: string; k: number }
  | { kind: "phrase"; field: string; terms: string[]; offsets: number[] }
  | { kind: "keyword"; field: string; value: string }
  | { kind: "year"; lo: number; hi: number }
  | { kind: "all" }
  | { kind: "none" }
  | { kind: "bool"; clauses: { occur: "must" | "should" | "not"; node: Node }[] };

export class QueryError extends Error {
  pos: number;
  constructor(message: string, pos: number) {
    super(message);
    this.pos = pos;
  }
}

const TEXT_FIELDS = ["title", "body"];
const KEYWORD_FIELDS = ["subject", "author", "shelf"];

// words, +must, -not, "phrases", pre*, fuzzy~1, field:..., year:[a TO b], (groups), AND, OR, NOT
export function parse(q: string): Node {
  let i = 0;
  const fail = (m: string, at = i): never => { throw new QueryError(m, at); };
  const ws = (): void => { while (i < q.length && /\s/.test(q[i])) i++; };
  const stop = /[\s()[\]"~:{}^]/;
  const word = (): string => { const s = i; while (i < q.length && !stop.test(q[i])) i++; return q.slice(s, i); };
  const op = (w: string): boolean => {
    ws();
    if (!q.startsWith(w, i) || (i + w.length < q.length && !stop.test(q[i + w.length]))) return false;
    i += w.length;
    return true;
  };
  const perField = (field: string, make: (f: string) => Node): Node => {
    const c = (field ? [field] : TEXT_FIELDS).map(make).filter((n) => n.kind !== "none");
    if (!c.length) return { kind: "none" };
    return c.length === 1 ? c[0] : { kind: "bool", clauses: c.map((node) => ({ occur: "should", node })) };
  };
  const ofTokens = (f: string, t: Token[]): Node => {
    if (!t.length) return { kind: "none" };
    if (t.length === 1) return { kind: "term", field: f, term: t[0].term };
    return { kind: "phrase", field: f, terms: t.map((x) => x.term), offsets: t.map((x) => x.pos - t[0].pos) };
  };
  const atom = (field: string): Node => {
    ws();
    const st = i;
    if (q[i] === "(") {
      i++;
      const n = group(field);
      ws();
      if (q[i] !== ")") fail("expected ')'");
      i++;
      return n;
    }
    if (q[i] === '"') {
      i++;
      const e = q.indexOf('"', i);
      if (e < 0) fail("unfinished quotation", st);
      const text = q.slice(i, e);
      i = e + 1;
      if (KEYWORD_FIELDS.includes(field)) return { kind: "keyword", field, value: text };
      return perField(field, (f) => ofTokens(f, analyze(text)));
    }
    const w = word();
    if (w && q[i] === ":") {
      if (![...TEXT_FIELDS, ...KEYWORD_FIELDS, "year"].includes(w)) fail(`unknown field "${w}"`, st);
      i++;
      return atom(w);
    }
    if (field === "year") {
      if (q[i] === "[") {
        const m = /^\[\s*(\d+|\*)\s+TO\s+(\d+|\*)\s*\]/.exec(q.slice(i));
        if (!m) return fail("[from TO to] expected");
        i += m[0].length;
        return { kind: "year", lo: m[1] === "*" ? -Infinity : +m[1], hi: m[2] === "*" ? Infinity : +m[2] };
      }
      if (!/^\d+$/.test(w)) fail("year expected", st);
      return { kind: "year", lo: +w, hi: +w };
    }
    if (!w) return fail(i < q.length ? `unexpected '${q[i]}'` : "query expected");
    if (KEYWORD_FIELDS.includes(field)) return { kind: "keyword", field, value: w };
    if (w === "*") return { kind: "all" };
    if (w.endsWith("*")) return perField(field, (f) => ({ kind: "prefix", field: f, term: normalize(w.slice(0, -1)) }));
    if (q[i] === "~") {
      i++;
      let k = 2;
      if (/[0-9]/.test(q[i] ?? "")) { k = +q[i]; i++; if (k > 3) fail("at most 3 edits", i - 1); }
      return perField(field, (f) => ({ kind: "fuzzy", field: f, term: normalize(w), k }));
    }
    return perField(field, (f) => ofTokens(f, analyze(w)));
  };
  type Clause = { occur: "must" | "should" | "not"; node: Node };
  const unary = (field: string): Clause => {
    ws();
    if (op("NOT")) {
      const n = unary(field);
      return n.occur === "not" ? { occur: "should", node: n.node } : { occur: "not", node: n.node };
    }
    if (q[i] === "+") { i++; return { occur: "must", node: atom(field) }; }
    if (q[i] === "-") { i++; return { occur: "not", node: atom(field) }; }
    return { occur: "should", node: atom(field) };
  };
  const close = (c: Clause[]): Node => {
    const kept = c.filter((x) => x.node.kind !== "none");
    if (!kept.length) return { kind: "none" };
    if (kept.length === 1 && kept[0].occur !== "not") return kept[0].node;
    if (kept.every((x) => x.occur === "not")) kept.unshift({ occur: "must", node: { kind: "all" } });
    return { kind: "bool", clauses: kept };
  };
  const group = (field: string): Node => {
    const c: Clause[] = [];
    for (;;) {
      ws();
      if (i >= q.length || q[i] === ")") break;
      if (op("OR")) {
        if (!c.length) fail("OR needs a clause on its left");
        ws();
        if (i >= q.length) fail("OR needs a clause on its right");
      }
      const part = [unary(field)];
      while (op("AND")) { ws(); if (i >= q.length) fail("AND needs a clause on its right"); part.push(unary(field)); }
      if (part.length > 1) {
        for (const p of part) if (p.occur === "should") p.occur = "must";
        c.push({ occur: "should", node: close(part) });
      } else c.push(part[0]);
    }
    if (!c.length) fail("query expected");
    return close(c);
  };
  const n = group("");
  ws();
  if (i < q.length) fail(`unexpected '${q[i]}'`);
  return n;
}

// Optimal string alignment distance (insert, delete, substitute, swap neighbours).
export function osa(a: string, b: string): number {
  const x = [...a], y = [...b];
  const d: number[][] = [];
  for (let i = 0; i <= x.length; i++) {
    d.push([]);
    for (let j = 0; j <= y.length; j++) {
      if (!i || !j) { d[i][j] = i + j; continue; }
      d[i][j] = Math.min(d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + (x[i - 1] === y[j - 1] ? 0 : 1));
      if (i > 1 && j > 1 && x[i - 1] === y[j - 2] && x[i - 2] === y[j - 1]) d[i][j] = Math.min(d[i][j], d[i - 2][j - 2] + 1);
    }
  }
  return d[x.length][y.length];
}

export interface Hit {
  doc: number;
  score: number;
}
export interface Part {
  label: string;
  value: number;
  tf: number;
  df: number;
  len: number;
}

export class Catalogue {
  docs: Doc[];
  fields: FieldIndex[];
  keywords = new Map<string, Map<string, number[]>>();

  constructor(docs: Doc[]) {
    this.docs = docs;
    this.fields = TEXT_FIELDS.map((name) => ({ name, terms: new Map(), lengths: [], total: 0, withLength: 0 }));
    for (const f of KEYWORD_FIELDS) this.keywords.set(f, new Map());
    docs.forEach((d, n) => {
      for (const f of this.fields) {
        const t = analyze(f.name === "title" ? d.title : d.body);
        f.lengths.push(t.length);
        f.total += t.length;
        if (t.length) f.withLength++;
        for (const tok of t) {
          let l = f.terms.get(tok.term);
          if (!l) f.terms.set(tok.term, (l = []));
          const last = l[l.length - 1];
          if (last && last.doc === n) last.positions.push(tok.pos);
          else l.push({ doc: n, positions: [tok.pos] });
        }
      }
      for (const [f, m] of this.keywords)
        for (const v of new Set((d as unknown as Record<string, string[]>)[f])) {
          if (!m.has(v)) m.set(v, []);
          m.get(v)!.push(n);
        }
    });
  }

  field(name: string): FieldIndex {
    return this.fields[TEXT_FIELDS.indexOf(name)];
  }

  stats(field: string, term: string): TermStats {
    const f = this.field(field), l = f.terms.get(term) ?? [];
    let cf = 0;
    for (const p of l) cf += p.positions.length;
    return { docs: this.docs.length, df: l.length, cf, total: f.total, avg: f.withLength ? f.total / f.withLength : 1 };
  }

  private phrase(n: { field: string; terms: string[]; offsets: number[] }): Map<number, number> {
    const out = new Map<number, number>();
    const f = this.field(n.field);
    const maps = n.terms.map((t) => new Map((f.terms.get(t) ?? []).map((p) => [p.doc, new Set(p.positions)])));
    for (const [doc, first] of maps[0]) {
      let c = 0;
      for (const p of first) if (maps.every((m, k) => m.get(doc)?.has(p - n.offsets[0] + n.offsets[k]))) c++;
      if (c) out.set(doc, c);
    }
    return out;
  }

  private fuzzyTerms(field: string, term: string, k: number): [number, string][] {
    const c: [number, string][] = [];
    for (const t of this.field(field).terms.keys()) { const d = osa(term, t); if (d <= k) c.push([d, t]); }
    c.sort((a, b) => a[0] - b[0] || (a[1] < b[1] ? -1 : 1));
    return c.slice(0, 50);
  }

  // Every matching document with its score.
  evaluate(n: Node, model: Model, boost = 1): Map<number, number> {
    const out = new Map<number, number>();
    const addTerm = (field: string, term: string, b: number): void => {
      const s = this.stats(field, term), f = this.field(field);
      for (const p of f.terms.get(term) ?? []) out.set(p.doc, (out.get(p.doc) ?? 0) + b * score(model, s, p.positions.length, f.lengths[p.doc]));
    };
    if (n.kind === "term") addTerm(n.field, n.term, boost);
    else if (n.kind === "phrase") {
      const f = this.field(n.field);
      for (const [doc, c] of this.phrase(n)) {
        let v = 0;
        for (const t of n.terms) v += boost * score(model, this.stats(n.field, t), c, f.lengths[doc]);
        out.set(doc, v);
      }
    } else if (n.kind === "prefix") {
      for (const [t, l] of this.field(n.field).terms) if (t.startsWith(n.term)) for (const p of l) out.set(p.doc, boost);
    } else if (n.kind === "fuzzy") {
      for (const [d, t] of this.fuzzyTerms(n.field, n.term, n.k)) addTerm(n.field, t, boost * (1 - d / (1 + Math.max([...n.term].length, [...t].length))));
    } else if (n.kind === "keyword") {
      for (const d of this.keywords.get(n.field)!.get(n.value) ?? []) out.set(d, boost * keywordScore(model, this.keywords.get(n.field)!, n.value, this.docs.length));
    } else if (n.kind === "year") {
      this.docs.forEach((d, k) => { if (d.year >= n.lo && d.year <= n.hi) out.set(k, boost); });
    } else if (n.kind === "all") {
      this.docs.forEach((_, k) => out.set(k, boost));
    } else if (n.kind === "bool") {
      const parts = n.clauses.map((c) => ({ occur: c.occur, m: this.evaluate(c.node, model, boost) }));
      const must = parts.filter((p) => p.occur === "must"), should = parts.filter((p) => p.occur === "should");
      const cand = new Set<number>();
      if (must.length) for (const d of must[0].m.keys()) cand.add(d);
      else for (const s of should) for (const d of s.m.keys()) cand.add(d);
      for (const d of cand) {
        if (!must.every((p) => p.m.has(d)) || parts.some((p) => p.occur === "not" && p.m.has(d))) continue;
        let v = 0;
        for (const p of parts) if (p.occur !== "not") v += p.m.get(d) ?? 0;
        out.set(d, v);
      }
    }
    return out;
  }

  search(n: Node, model: Model, k: number): { hits: Hit[]; total: number; all: number[] } {
    const m = this.evaluate(n, model);
    const hits = [...m].map(([doc, s]) => ({ doc, score: s })).sort((a, b) => b.score - a.score || a.doc - b.doc);
    return { hits: hits.slice(0, k), total: hits.length, all: hits.map((h) => h.doc) };
  }

  // The scored leaves of a query with what each contributed to one document.
  explain(n: Node, model: Model, doc: number, boost = 1): Part[] {
    const value = this.evaluate(n, model, boost).get(doc);
    if (value === undefined) return [];
    if (n.kind === "bool") return n.clauses.filter((c) => c.occur !== "not").flatMap((c) => this.explain(c.node, model, doc, boost));
    const name = describe(n);
    if (n.kind === "term") {
      const f = this.field(n.field), p = f.terms.get(n.term)!.find((x) => x.doc === doc)!;
      return [{ label: name, value, tf: p.positions.length, df: f.terms.get(n.term)!.length, len: f.lengths[doc] }];
    }
    if (n.kind === "phrase") return [{ label: name, value, tf: this.phrase(n).get(doc) ?? 0, df: 0, len: this.field(n.field).lengths[doc] }];
    return [{ label: name, value, tf: 0, df: 0, len: 0 }];
  }

  // Positions to mark in one field.
  marks(n: Node, doc: number, field: string): Set<number> {
    const out = new Set<number>();
    const add = (t: string): void => { for (const p of this.field(field).terms.get(t)?.find((x) => x.doc === doc)?.positions ?? []) out.add(p); };
    const go = (x: Node): void => {
      if (x.kind === "bool") x.clauses.forEach((c) => { if (c.occur !== "not") go(c.node); });
      else if (x.kind === "term" && x.field === field) add(x.term);
      else if (x.kind === "prefix" && x.field === field) for (const t of this.field(field).terms.keys()) { if (t.startsWith(x.term)) add(t); }
      else if (x.kind === "fuzzy" && x.field === field) this.fuzzyTerms(field, x.term, x.k).forEach(([, t]) => add(t));
      else if (x.kind === "phrase" && x.field === field) {
        const pos = x.terms.map((t) => new Set(this.field(field).terms.get(t)?.find((p) => p.doc === doc)?.positions ?? []));
        for (const p of pos[0]) if (pos.every((s, k) => s.has(p + x.offsets[k]))) x.offsets.forEach((o) => out.add(p + o));
      }
    };
    go(n);
    return out;
  }
}

function keywordScore(model: Model, m: Map<string, number[]>, value: string, docs: number): number {
  let total = 0;
  const withField = new Set<number>();
  for (const l of m.values()) { total += l.length; l.forEach((d) => withField.add(d)); }
  const df = m.get(value)!.length;
  return score(model, { docs, df, cf: df, total, avg: total / withField.size }, 1, 1);
}

export function describe(n: Node): string {
  switch (n.kind) {
    case "term": return `${n.field}: ${n.term}`;
    case "phrase": return `${n.field}: “${n.terms.join(" ")}”`;
    case "prefix": return `${n.field}: ${n.term}*`;
    case "fuzzy": return `${n.field}: ${n.term}~${n.k}`;
    case "keyword": return `${n.field}: ${n.value}`;
    case "year": return `year: ${n.lo}–${n.hi}`;
    case "all": return "everything";
    case "none": return "nothing";
    case "bool": return "(" + n.clauses.map((c) => (c.occur === "must" ? "+" : c.occur === "not" ? "−" : "") + describe(c.node)).join(" ") + ")";
  }
}
