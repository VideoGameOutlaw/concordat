// A Levenshtein automaton walked together with the word transducer.
import { Fst, intersect, Levenshtein, type Walk } from "../engine/fst.ts";
import type { Catalogue } from "../engine/index.ts";
import { segment, normalize } from "../engine/text.ts";
import { canvas, css, h, Player, TYPE } from "./dom.ts";
import { li } from "./skipping.ts";

interface Place { x: number; y: number }

export function wordsView(c: Catalogue): HTMLElement {
  const counts = new Map<string, number>();
  for (const d of c.docs) for (const t of segment(d.body)) { const w = normalize(d.body.slice(t.begin, t.end)); if (/^[a-z]+$/.test(w)) counts.set(w, (counts.get(w) ?? 0) + 1); }
  const words = [...counts.keys()].filter((w) => w.length > 2 && w.length < 9);
  let k = 1, letters = "c", fst = new Fst([["a", 0]]), walk: Walk[] = [], matches: { word: string; distance: number; weight: number }[] = [], chosen: string[] = [];
  let place: Place[] = [], depthMax = 1, rows = 1;

  const input = h("input", { type: "text", value: "clok", maxlength: "10", autocomplete: "off", spellcheck: "false", input: () => build() });
  const kSel = h("select", { change: () => { k = +kSel.value; build(); } }, ...[0, 1, 2].map((n) => h("option", n === 1 ? { value: String(n), selected: true } : { value: String(n) }, String(n))));
  const initials = [...new Set(words.map((w) => w[0]))].sort();
  const letter = h("select", { change: () => { letters = letter.value; build(); } }, ...initials.map((x) => h("option", x === "c" ? { value: x, selected: true } : { value: x }, `${x}…`)));
  const say = h("p", { class: "status" }), found = h("div"), facts = h("dl", { class: "facts" }), rowBox = h("div", { class: "scroll" });

  function layout(): void {
    // Longest distance from the root gives the column; a depth-first order gives the row.
    const col = fst.nodes.map(() => 0), order: number[] = [], seen = new Set<number>();
    const visit = (id: number): void => { if (seen.has(id)) return; seen.add(id); for (const a of fst.nodes[id].arcs) visit(a.to); order.push(id); };
    visit(fst.root);
    const topo = order.reverse();
    for (const id of topo) for (const a of fst.nodes[id].arcs) col[a.to] = Math.max(col[a.to], col[id] + 1);
    depthMax = Math.max(1, ...col);
    const perCol = new Map<number, number[]>();
    for (const id of topo) { const l = perCol.get(col[id]) ?? []; l.push(id); perCol.set(col[id], l); }
    rows = Math.max(...[...perCol.values()].map((l) => l.length));
    place = fst.nodes.map(() => ({ x: 0, y: 0 }));
    for (let cc = 0; cc <= depthMax; cc++) {
      const l = perCol.get(cc) ?? [];
      if (cc > 0) {
        // Order by the mean height of the states that lead here, so arcs cross less.
        const mean = new Map<number, number>();
        for (const id of l) {
          const ys = fst.nodes.flatMap((n) => (n.arcs.some((a) => a.to === id) ? [place[n.id].y] : []));
          mean.set(id, ys.reduce((a, b) => a + b, 0) / Math.max(1, ys.length));
        }
        l.sort((a, b) => mean.get(a)! - mean.get(b)! || a - b);
      }
      l.forEach((id, i) => { place[id] = { x: cc / depthMax, y: (i + 0.5) / l.length }; });
    }
  }

  const fig = canvas((w) => Math.max(260, Math.min(560, rows * (w < 500 ? 25 : 30) + 40)), "Word transducer; states reached by the automaton are coloured", (g, w, ht) => {
    const pad = 16, X = (p: Place): number => pad + p.x * (w - 2 * pad), Y = (p: Place): number => 12 + p.y * (ht - 24);
    const done = walk.slice(0, player.at), live = new Set<string>(), dead = new Set<string>(), hit = new Set<number>([fst.root]);
    for (const s of done) { const key = `${s.from}/${s.label}`; if (s.row) { live.add(key); hit.add(s.to); } else dead.add(key); }
    const final = new Set(done.filter((s) => s.match).map((s) => s.to));
    const now = walk[player.at - 1];
    const small = w < 500;
    g.font = `${small ? 12 : 14}px ${TYPE}`;
    g.textAlign = "center";
    g.textBaseline = "middle";
    for (const n of fst.nodes)
      for (const a of n.arcs) {
        const p = place[n.id], q = place[a.to], key = `${n.id}/${a.label}`, x1 = X(p), y1 = Y(p), x2 = X(q), y2 = Y(q);
        const cur = now && now.from === n.id && now.label === a.label;
        g.strokeStyle = live.has(key) ? css("--stamp") : dead.has(key) ? css("--red") : "#c9bd9c";
        g.lineWidth = cur ? 3.5 : live.has(key) ? 2 : 1;
        g.setLineDash(dead.has(key) && !live.has(key) ? [3, 3] : []);
        g.beginPath();
        g.moveTo(x1, y1);
        g.bezierCurveTo(x1 + (x2 - x1) * 0.45, y1, x1 + (x2 - x1) * 0.55, y2, x2, y2);
        g.stroke();
        g.setLineDash([]);
        // Several arcs may share both ends; spread their letters along the line.
        const same = n.arcs.filter((o) => o.to === a.to), t = 0.5 + (same.indexOf(a) - (same.length - 1) / 2) * 0.16;
        const u = 1 - t, lx = u * u * u * x1 + 3 * u * u * t * (x1 + (x2 - x1) * 0.45) + 3 * u * t * t * (x1 + (x2 - x1) * 0.55) + t * t * t * x2, ly = (u * u * u + 3 * u * u * t) * y1 + (3 * u * t * t + t * t * t) * y2;
        g.fillStyle = css("--card");
        g.fillRect(lx - 5, ly - 7, 10, 14);
        g.fillStyle = live.has(key) ? css("--stamp") : dead.has(key) ? css("--red") : css("--faint");
        g.fillText(a.label, lx, ly);
      }
    for (const n of fst.nodes) {
      const p = place[n.id];
      g.beginPath();
      g.arc(X(p), Y(p), small ? 4.5 : 6, 0, 7);
      g.fillStyle = final.has(n.id) ? css("--green") : hit.has(n.id) ? css("--stamp") : "#fffdf4";
      g.fill();
      g.strokeStyle = css("--ink");
      g.lineWidth = 1;
      g.stroke();
      if (n.final) { g.beginPath(); g.arc(X(p), Y(p), small ? 7 : 9, 0, 7); g.stroke(); }
    }
  });
  const player = new Player(0, 9, () => { fig.redraw(); tell(); });

  function tell(): void {
    const s = walk[player.at - 1], word = input.value.toLowerCase();
    const got = walk.slice(0, player.at).filter((x) => x.match);
    if (!s) say.textContent = "The walk starts at the left. Each arc spells a letter; the automaton keeps one row of edit distances.";
    else if (!s.row) say.textContent = `“${s.prefix}”: every distance in the row is now above ${k}, so nothing that begins this way can match. The whole branch is dropped.`;
    else if (s.match) say.textContent = `“${s.prefix}” is a word, ${s.match.distance} ${s.match.distance === 1 ? "edit" : "edits"} from “${word}”. It occurs ${s.match.weight} times.`;
    else say.textContent = `“${s.prefix}” can still become a match, so the walk goes on.`;
    const row = s?.row ?? (s ? null : new Levenshtein(word, k).start());
    rowBox.replaceChildren(row ? h("table", {}, h("tbody", {}, h("tr", {}, ...["", ...word].map((ch) => h("th", { class: "n" }, ch || "∅"))), h("tr", {}, ...row.map((x) => h("td", { class: "n" }, x > k ? `>${k}` : String(x)))))) : h("p", { class: "status" }, "The row is dead."));
    found.replaceChildren(...got.sort((a, b) => a.match!.distance - b.match!.distance || b.match!.weight - a.match!.weight).map((x) => h("p", { class: "status", style: "margin:0" }, `${x.match!.word}: ${x.match!.distance} away, ${x.match!.weight} times`)));
    if (!got.length) found.replaceChildren(h("p", { class: "status", style: "margin:0" }, "none yet"));
    const tried = new Set(walk.slice(0, player.at).map((x) => x.prefix)).size;
    facts.replaceChildren(h("dt", {}, "words in the drawer"), h("dd", {}, String(chosen.length)), h("dt", {}, "letters, as a list"), h("dd", {}, String(chosen.join("").length)),
      h("dt", {}, "states, as a transducer"), h("dd", {}, String(fst.nodes.length)), h("dt", {}, "arcs tried"), h("dd", {}, `${tried} of ${walk.length}`));
  }

  function build(): void {
    const w = input.value.toLowerCase().replace(/[^a-z]/g, "");
    chosen = words.filter((x) => x[0] === letters).sort().slice(0, 34);
    fst = new Fst(chosen.map((x) => [x, counts.get(x)!]));
    ({ walk, matches } = intersect(fst, new Levenshtein(w, k)));
    layout();
    player.reset(walk.length, walk.length);
    fig.el.setAttribute("aria-label", `Word transducer of ${chosen.length} words. Matches: ${matches.map((m) => m.word).join(", ") || "none"}.`);
  }
  const el = h("div", {},
    h("div", { class: "intro" }, h("h2", {}, "Finding words that are nearly right"), h("p", {}, "The word list is folded into a transducer: shared beginnings and shared endings are stored once, and counts ride along the arcs. A misspelt word becomes a second machine, and the two are walked together. A branch is abandoned as soon as no ending could save it.")),
    h("div", { class: "controls" }, h("label", { class: "grow" }, "Misspelt word", input), h("label", {}, "Edits allowed", kSel), h("label", {}, "Words from", letter)),
    h("div", { class: "cols" },
      h("div", { class: "card plain" }, h("ul", { class: "legend" }, li("#2c3d73", "alive"), li("#a8322a", "cut off here"), li("#3c6b48", "match"), li("#fffdf4", "not reached")), h("figure", { class: "figure" }, fig.el), player.bar),
      h("div", { class: "card plain" }, h("h3", {}, "The walk"), say, h("h3", {}, "Row of distances"), rowBox, h("h3", { style: "margin-top:14px" }, "Found"), found, h("h3", { style: "margin-top:14px" }, "Size"), facts)));
  build();
  return el;
}
