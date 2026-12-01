// Block-Max WAND over in-memory lists, recording every step so the page can replay it.
import type { Catalogue, Hit, Model } from "./index.ts";
import { score } from "./index.ts";

export const BLOCK = 8;

export interface List {
  label: string;
  docs: number[];
  scores: number[];
  blockMax: number[];
  max: number;
}
export type Event =
  | { kind: "pivot"; cursors: number[]; threshold: number; pivotList: number; pivotDoc: number; bound: number }
  | { kind: "skip"; cursors: number[]; threshold: number; bound: number; from: number; to: number }
  | { kind: "jump"; cursors: number[]; threshold: number; list: number; from: number; to: number }
  | { kind: "score"; cursors: number[]; threshold: number; doc: number; score: number; entered: boolean }
  | { kind: "done"; cursors: number[]; threshold: number };

export function lists(c: Catalogue, terms: { field: string; term: string }[], model: Model): List[] {
  return terms.map(({ field, term }) => {
    const f = c.field(field), s = c.stats(field, term), p = f.terms.get(term) ?? [];
    const scores = p.map((x) => score(model, s, x.positions.length, f.lengths[x.doc]));
    const blockMax: number[] = [];
    for (let i = 0; i < p.length; i += BLOCK) blockMax.push(Math.max(...scores.slice(i, i + BLOCK)));
    return { label: term, docs: p.map((x) => x.doc), scores, blockMax, max: Math.max(0, ...scores) };
  });
}

const END = Infinity;

export function blockMaxWand(ls: List[], k: number, useBlocks = true): { hits: Hit[]; events: Event[]; scored: number } {
  const n = ls.length, cur = ls.map(() => 0), events: Event[] = [];
  const doc = (i: number): number => (cur[i] < ls[i].docs.length ? ls[i].docs[cur[i]] : END);
  const heap: Hit[] = [];
  let scored = 0;
  const theta = (): number => (heap.length < k ? -1 : heap[heap.length - 1].score);
  const push = (h: Hit): boolean => {
    if (heap.length >= k && h.score <= theta()) return false;
    heap.push(h);
    heap.sort((a, b) => b.score - a.score || a.doc - b.doc);
    if (heap.length > k) heap.pop();
    return true;
  };
  const advance = (i: number, to: number): void => {
    while (cur[i] < ls[i].docs.length && ls[i].docs[cur[i]] < to) cur[i]++;
  };
  for (;;) {
    const ord = ls.map((_, i) => i).sort((a, b) => doc(a) - doc(b) || a - b);
    const th = theta();
    let sum = 0, p = -1;
    for (let j = 0; j < n; j++) {
      if (doc(ord[j]) === END) break;
      sum += ls[ord[j]].max;
      if (sum * (1 + 1e-9) > th) { p = j; break; }
    }
    if (p < 0) { events.push({ kind: "done", cursors: [...cur], threshold: th }); break; }
    const d = doc(ord[p]);
    while (p + 1 < n && doc(ord[p + 1]) === d) p++;
    events.push({ kind: "pivot", cursors: [...cur], threshold: th, pivotList: ord[p], pivotDoc: d, bound: sum });
    if (useBlocks) {
      let bm = 0, end = END;
      for (let j = 0; j <= p; j++) {
        // Find the block that would hold d without reading its postings.
        const l = ls[ord[j]];
        let b = Math.floor(cur[ord[j]] / BLOCK);
        while (b < l.blockMax.length && l.docs[Math.min(l.docs.length, (b + 1) * BLOCK) - 1] < d) b++;
        if (b < l.blockMax.length) { bm += l.blockMax[b]; end = Math.min(end, l.docs[Math.min(l.docs.length, (b + 1) * BLOCK) - 1]); }
      }
      if (bm * (1 + 1e-9) <= th) {
        let to = end === END ? END : end + 1;
        if (p + 1 < n) to = Math.min(to, doc(ord[p + 1]));
        const from = doc(ord[0]);
        for (let j = 0; j <= p; j++) advance(ord[j], to);
        events.push({ kind: "skip", cursors: [...cur], threshold: th, bound: bm, from, to });
        continue;
      }
    }
    if (doc(ord[0]) === d) {
      let s = 0;
      for (let i = 0; i < n; i++) if (doc(i) === d) s += ls[i].scores[cur[i]];
      scored++;
      const entered = push({ doc: d, score: s });
      events.push({ kind: "score", cursors: [...cur], threshold: theta(), doc: d, score: s, entered });
      for (let i = 0; i < n; i++) if (doc(i) === d) cur[i]++;
    } else {
      for (let j = 0; j <= p && doc(ord[j]) < d; j++) {
        const i = ord[j], from = doc(i);
        advance(i, d);
        events.push({ kind: "jump", cursors: [...cur], threshold: th, list: i, from, to: d });
      }
    }
  }
  return { hits: heap, events, scored };
}
