// Segment life cycle: buffer, flush, delete, and size-tiered merging of adjacent runs (the C++ engine's policy).

export interface Segment { id: number; docs: number[]; dead: Set<number> }
export interface Merge { inputs: number[]; output: number; dropped: number }

export class Segments {
  buffer: number[] = [];
  list: Segment[] = [];
  nextDoc = 0;
  nextSeg = 1;
  factor: number;
  floor: number;
  written = 0; // documents written by flushes and merges

  constructor(factor = 4, floor = 8) {
    this.factor = factor;
    this.floor = floor;
  }
  add(n: number): void {
    for (let i = 0; i < n; i++) this.buffer.push(this.nextDoc++);
  }
  flush(): Segment | null {
    if (!this.buffer.length) return null;
    const s = { id: this.nextSeg++, docs: this.buffer, dead: new Set<number>() };
    this.written += s.docs.length;
    this.buffer = [];
    this.list.push(s);
    return s;
  }
  erase(doc: number): boolean {
    const b = this.buffer.indexOf(doc);
    if (b >= 0) { this.buffer.splice(b, 1); return true; }
    for (const s of this.list) if (s.docs.includes(doc) && !s.dead.has(doc)) { s.dead.add(doc); return true; }
    return false;
  }
  live(): number[] {
    return [...this.list.flatMap((s) => s.docs.filter((d) => !s.dead.has(d))), ...this.buffer];
  }
  pick(): [number, number] | null {
    const n = this.list.length;
    const level = (s: Segment): number => Math.log(Math.max(s.docs.length - s.dead.size, this.floor)) / Math.log(this.factor);
    for (let i = 0; i < n; i++) if (this.list[i].dead.size * 2 > this.list[i].docs.length) return [i, i + 1];
    for (let start = 0; start < n; ) {
      const top = Math.max(...this.list.slice(start).map(level));
      let end = n;
      while (end > start + 1 && level(this.list[end - 1]) < top - 0.75) end--;
      if (end - start >= this.factor) return [start, start + this.factor];
      start = end;
    }
    return null;
  }
  merge(): Merge | null {
    const w = this.pick();
    if (!w) return null;
    const inputs = this.list.slice(w[0], w[1]);
    const docs = inputs.flatMap((s) => s.docs.filter((d) => !s.dead.has(d)));
    const out: Segment = { id: this.nextSeg++, docs, dead: new Set() };
    this.written += docs.length;
    this.list.splice(w[0], w[1] - w[0], ...(docs.length ? [out] : []));
    return { inputs: inputs.map((s) => s.id), output: out.id, dropped: inputs.reduce((a, s) => a + s.dead.size, 0) };
  }
}
