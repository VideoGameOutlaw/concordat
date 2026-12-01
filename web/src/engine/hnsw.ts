// Hierarchical navigable small world graph in the plane, with a recorded search.
import { Rng } from "./rng.ts";

export type Point = [number, number];
export interface Near { d: number; id: number }
export interface Visit { level: number; from: number; id: number; d: number; kept: boolean }

const dist = (a: Point, b: Point): number => (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2;
const order = (a: Near, b: Near): number => a.d - b.d || a.id - b.id;

export class Hnsw {
  points: Point[] = [];
  level: number[] = [];
  links: number[][][] = []; // [node][level]
  entry = 0;
  m: number;
  efBuild: number;
  private rng: Rng;

  constructor(m = 4, efBuild = 24, seed = 5) {
    this.m = m;
    this.efBuild = efBuild;
    this.rng = new Rng(seed);
  }

  private layer(q: Point, entry: Near[], ef: number, lv: number, log?: Visit[]): Near[] {
    const seen = new Set(entry.map((e) => e.id)), todo = [...entry].sort(order), top = [...entry].sort(order);
    while (todo.length) {
      const c = todo.shift()!;
      if (top.length >= ef && order(c, top[top.length - 1]) > 0) break;
      for (const n of this.links[c.id][lv]) {
        if (seen.has(n)) continue;
        seen.add(n);
        const x = { d: dist(q, this.points[n]), id: n };
        const kept = top.length < ef || order(x, top[top.length - 1]) < 0;
        log?.push({ level: lv, from: c.id, id: n, d: x.d, kept });
        if (!kept) continue;
        todo.push(x);
        todo.sort(order);
        top.push(x);
        top.sort(order);
        if (top.length > ef) top.pop();
      }
    }
    return top;
  }

  private choose(cand: Near[], m: number): number[] {
    const keep: number[] = [], rest: number[] = [];
    for (const c of [...cand].sort(order)) {
      if (keep.length >= m) break;
      (keep.every((k) => dist(this.points[c.id], this.points[k]) >= c.d) ? keep : rest).push(c.id);
    }
    for (const r of rest) if (keep.length < m) keep.push(r);
    return keep;
  }

  add(p: Point): void {
    const id = this.points.length;
    const lv = Math.min(5, Math.floor(-Math.log(1 - this.rng.unit()) / Math.log(this.m)));
    this.points.push(p);
    this.level.push(lv);
    this.links.push(Array.from({ length: lv + 1 }, () => []));
    if (id === 0) return;
    let ep: Near[] = [{ d: dist(p, this.points[this.entry]), id: this.entry }];
    const top = this.level[this.entry];
    for (let l = top; l > lv; l--) ep = this.layer(p, [ep[0]], 1, l);
    for (let l = Math.min(top, lv); l >= 0; l--) {
      ep = this.layer(p, ep, this.efBuild, l);
      this.links[id][l] = this.choose(ep, this.m);
      const cap = l ? this.m : 2 * this.m;
      for (const n of this.links[id][l]) {
        const ln = this.links[n][l];
        ln.push(id);
        if (ln.length > cap) this.links[n][l] = this.choose(ln.map((x) => ({ d: dist(this.points[n], this.points[x]), id: x })), cap);
      }
    }
    if (lv > top) this.entry = id;
  }

  search(q: Point, k: number, ef: number): { result: Near[]; log: Visit[] } {
    const log: Visit[] = [];
    let ep: Near[] = [{ d: dist(q, this.points[this.entry]), id: this.entry }];
    log.push({ level: this.level[this.entry], from: this.entry, id: this.entry, d: ep[0].d, kept: true });
    for (let l = this.level[this.entry]; l > 0; l--) ep = this.layer(q, [ep[0]], 1, l, log);
    return { result: this.layer(q, ep, Math.max(ef, k), 0, log).slice(0, k), log };
  }

  exact(q: Point, k: number): Near[] {
    return this.points.map((p, id) => ({ d: dist(q, p), id })).sort(order).slice(0, k);
  }
}
