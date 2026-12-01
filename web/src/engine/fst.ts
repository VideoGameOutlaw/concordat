// A minimal acyclic transducer built incrementally from sorted words, and a Levenshtein automaton to intersect with it.

export interface FstArc { label: string; out: number; to: number }
export interface FstNode { id: number; final: boolean; finalOut: number; arcs: FstArc[] }

export class Fst {
  nodes: FstNode[] = [];
  root = 0;

  // Keys strictly increasing by code unit.
  constructor(entries: [string, number][]) {
    interface Build { final: boolean; finalOut: number; arcs: FstArc[] }
    const fresh = (): Build => ({ final: false, finalOut: 0, arcs: [] });
    const registry = new Map<string, number>();
    const freeze = (n: Build): number => {
      const key = JSON.stringify([n.final, n.finalOut, n.arcs.map((a) => [a.label, a.out, a.to])]);
      const old = registry.get(key);
      if (old !== undefined) return old;
      const id = this.nodes.length;
      this.nodes.push({ id, ...n });
      registry.set(key, id);
      return id;
    };
    const path: Build[] = [fresh()];
    const unwind = (keep: number): void => {
      while (path.length > keep + 1) {
        const id = freeze(path.pop()!);
        const arcs = path[path.length - 1].arcs;
        arcs[arcs.length - 1].to = id;
      }
    };
    let last = "";
    entries.forEach(([key, value], n) => {
      if (n && key <= last) throw new Error("keys must increase");
      let c = 0, out = value;
      while (c < key.length && c < last.length && key[c] === last[c]) c++;
      unwind(c);
      for (let i = 0; i < c; i++) {
        const a = path[i].arcs[path[i].arcs.length - 1], shared = Math.min(a.out, out), rest = a.out - shared;
        a.out = shared;
        out -= shared;
        if (rest) {
          for (const b of path[i + 1].arcs) b.out += rest;
          if (path[i + 1].final) path[i + 1].finalOut += rest;
        }
      }
      for (let i = c; i < key.length; i++) {
        path[path.length - 1].arcs.push({ label: key[i], out: i === c ? out : 0, to: -1 });
        path.push(fresh());
      }
      path[path.length - 1].final = true;
      path[path.length - 1].finalOut = key.length === c ? out : 0;
      last = key;
    });
    unwind(0);
    this.root = freeze(path[0]);
  }

  get(key: string): number | undefined {
    let n = this.nodes[this.root], out = 0;
    for (const c of key) {
      const a = n.arcs.find((x) => x.label === c);
      if (!a) return undefined;
      out += a.out;
      n = this.nodes[a.to];
    }
    return n.final ? out + n.finalOut : undefined;
  }
}

export class Levenshtein {
  word: string;
  k: number;
  constructor(word: string, k: number) {
    this.word = word;
    this.k = k;
  }
  start(): number[] {
    return [...this.word, ""].map((_, i) => Math.min(i, this.k + 1));
  }
  step(row: number[], c: string): number[] | null {
    const out = [Math.min(row[0] + 1, this.k + 1)];
    for (let i = 1; i < row.length; i++)
      out.push(Math.min(row[i] + 1, out[i - 1] + 1, row[i - 1] + (this.word[i - 1] === c ? 0 : 1), this.k + 1));
    return Math.min(...out) <= this.k ? out : null;
  }
  accepts(row: number[]): boolean {
    return row[row.length - 1] <= this.k;
  }
}

export interface Walk {
  from: number;
  to: number;
  label: string;
  prefix: string;
  row: number[] | null; // null: the automaton died on this arc
  match?: { word: string; distance: number; weight: number };
}

// Depth-first intersection; every arc tried is recorded.
export function intersect(fst: Fst, lev: Levenshtein): { walk: Walk[]; matches: { word: string; distance: number; weight: number }[] } {
  const walk: Walk[] = [], matches: { word: string; distance: number; weight: number }[] = [];
  const go = (id: number, row: number[], prefix: string, out: number): void => {
    for (const a of fst.nodes[id].arcs) {
      const next = lev.step(row, a.label), w: Walk = { from: id, to: a.to, label: a.label, prefix: prefix + a.label, row: next };
      walk.push(w);
      if (!next) continue;
      const n = fst.nodes[a.to];
      if (n.final && lev.accepts(next)) {
        w.match = { word: w.prefix, distance: next[next.length - 1], weight: out + a.out + n.finalOut };
        matches.push(w.match);
      }
      go(a.to, next, w.prefix, out + a.out);
    }
  };
  const s = lev.start();
  if (fst.nodes[fst.root].final && lev.accepts(s)) matches.push({ word: "", distance: s[s.length - 1], weight: fst.nodes[fst.root].finalOut });
  go(fst.root, s, "", 0);
  return { walk, matches };
}
