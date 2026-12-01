// The page's generated library. Grammar-written titles, word-class chains for the abstracts; nothing is quoted.
import type { Doc } from "./index.ts";
import { Rng } from "./rng.ts";

export const SUBJECTS: Record<string, string[]> = {
  tides: "tide harbour moon current estuary gauge ebb spring storm channel shoal level coast pilot".split(" "),
  bees: "hive swarm queen comb nectar forage keeper honey brood clover wax drone orchard season".split(" "),
  bridges: "arch span pier cable girder river load stone truss deck flood mason timber crossing".split(" "),
  stars: "comet orbit lens meridian eclipse catalogue planet observer parallax nebula dust spectrum night clock".split(" "),
  bread: "oven flour leaven crust mill grain baker salt rye dough loaf hearth harvest guild".split(" "),
  maps: "survey chart compass projection border scale atlas engraver route valley legend contour station chain".split(" "),
  clocks: "escapement pendulum spring gear tower hour maker balance dial weight chime bell longitude wheel".split(" "),
  gardens: "rose hedge seed orchard frost soil terrace glasshouse fountain walk herb bulb moss border".split(" "),
};
const GENERAL = "history account method letter record study observation village winter summer early later northern southern old new great small patient careful common rare paper copper iron glass silver water wind light shadow market school council journey family workshop notebook drawing instrument question answer theory practice custom law".split(" ");
const NOUNS = "history account method letter record study observation journey drawing question theory notebook".split(" ");
const VERBS = "measured described compared repaired copied found kept lost weighed drew counted named".split(" ");
const JOIN = "the of and a in to with from for by on that was is at as were which under between".split(" ");
const AUTHORS = ["Orla Venn", "Tomas Reik", "Ines Caldera", "Piet Marlow", "Hana Sorel", "Bram Aldous", "Lucia Ferro", "Edda Lindqvist", "Marcus Thole", "Yuki Amano", "Pilar Quint", "Nell Harrow"];
const SHELVES = ["reading room", "stacks", "annexe", "rare books", "map room"];

export function makeLibrary(n: number, seed: number): Doc[] {
  const r = new Rng(seed), names = Object.keys(SUBJECTS), docs: Doc[] = [];
  const zipf = (len: number): number => Math.min(len - 1, Math.floor(Math.exp(r.unit() * Math.log(len + 1)) - 1));
  const cap = (s: string): string => s[0].toUpperCase() + s.slice(1);
  for (let k = 0; k < n; k++) {
    const a = names[r.below(names.length)], b = r.unit() < 0.35 ? names[r.below(names.length)] : a;
    const tw = (): string => { const w = SUBJECTS[r.unit() < 0.75 ? a : b]; return w[zipf(w.length)]; };
    const gw = (): string => GENERAL[zipf(GENERAL.length)];
    const other = (w: string): string => { for (;;) { const x = tw(); if (x !== w) return x; } };
    const noun = cap(NOUNS[r.below(NOUNS.length)]), one = tw(), two = other(one);
    const titles = [
      `The ${cap(one)} and the ${cap(two)}`, `${/^[AEIOU]/.test(noun) ? "An" : "A"} ${noun} of the ${cap(one)}`, `${cap(one)} under the ${cap(two)}`,
      `On the ${cap(gw())} ${cap(one)}`, `${cap(one)}, ${cap(two)} and ${cap(other(two))}`,
    ];
    let body = "", state = 0, since = 0;
    const len = 16 + r.below(44);
    for (let i = 0; i < len; i++) {
      let w: string;
      if (state === 0) { w = JOIN[zipf(JOIN.length)]; state = r.unit() < 0.4 ? 1 : 2; }
      else if (state === 1) { w = gw(); state = 2; }
      else if (state === 2) { w = tw(); state = r.unit() < 0.55 ? 3 : 0; }
      else { w = r.unit() < 0.6 ? VERBS[r.below(VERBS.length)] : gw(); state = 0; }
      const first = body === "" || body.endsWith(".");
      body += (body ? " " : "") + (first ? cap(w) : w);
      if (++since > 7 && r.unit() < 0.15 && i + 1 < len) { body += "."; since = 0; state = 0; }
    }
    docs.push({
      id: "c" + String(k).padStart(4, "0"), title: titles[r.below(5)], body: body + ".", subject: a === b ? [a] : [a, b],
      author: [AUTHORS[r.below(AUTHORS.length)]], shelf: [SHELVES[r.below(SHELVES.length)]], year: 1700 + Math.floor(300 * Math.sqrt(r.unit())),
    });
  }
  return docs;
}
