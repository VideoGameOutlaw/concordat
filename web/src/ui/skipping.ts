// Block-Max WAND replayed over the posting lists of a query.
import { analyze } from "../engine/text.ts";
import { BLOCK, blockMaxWand, lists, type Event as Ev, type List } from "../engine/wand.ts";
import type { Catalogue } from "../engine/index.ts";
import { canvas, css, h, Player, TYPE } from "./dom.ts";

export function skippingView(c: Catalogue): HTMLElement {
  let ls: List[] = [], ev: Ev[] = [], k = 5, useBlocks = true, scoredTotal = 0, matches = 0, hitsText = "";
  const input = h("input", { type: "text", value: "clock comet night old", autocomplete: "off", spellcheck: "false", input: () => build() });
  const kSel = h("select", { change: () => { k = +kSel.value; build(); } }, ...[1, 3, 5, 10, 20].map((n) => h("option", n === 5 ? { value: String(n), selected: true } : { value: String(n) }, String(n))));
  const mode = h("button", { class: "btn quiet", type: "button", "aria-pressed": "true", click: () => { useBlocks = !useBlocks; mode.setAttribute("aria-pressed", String(useBlocks)); build(); } }, "Use block maxima");
  const say = h("p", { class: "status" }), facts = h("dl", { class: "facts" });
  const ROW = 74, TOP = 10;

  const fig = canvas(() => TOP + Math.max(1, ls.length) * ROW + 34, "Posting lists as rows of blocks; height is the best score inside each block", (g, w) => {
    const n = c.docs.length, x0 = 4, span = w - 8, X = (d: number): number => x0 + (Math.min(d, n) / n) * span;
    const now = ev[player.at - 1], peak = Math.max(1e-9, ...ls.map((l) => l.max));
    const state = replay(player.at);
    ls.forEach((l, i) => {
      const y = TOP + i * ROW, base = y + 62;
      g.font = `14px ${TYPE}`;
      g.textBaseline = "top";
      for (let b = 0; b < l.blockMax.length; b++) {
        const a = X(l.docs[b * BLOCK]), e = X(l.docs[Math.min(l.docs.length, (b + 1) * BLOCK) - 1] + 1), ht = (l.blockMax[b] / peak) * 40;
        g.fillStyle = state.read[i][b] ? "rgba(44,61,115,.28)" : "rgba(120,110,90,.13)";
        g.fillRect(a, base - ht, Math.max(1.5, e - a), ht);
        g.strokeStyle = state.read[i][b] ? css("--stamp") : "#a59a82";
        g.lineWidth = 1;
        g.strokeRect(a + 0.5, base - ht + 0.5, Math.max(1, e - a - 1), ht);
      }
      for (let p = 0; p < l.docs.length; p++) {
        const b = Math.floor(p / BLOCK), hit = state.scored.has(l.docs[p]);
        g.fillStyle = hit ? css("--red") : state.read[i][b] ? css("--stamp") : "#b7ad96";
        g.fillRect(X(l.docs[p]), base, hit ? 2 : 1.2, hit ? 7 : 4);
      }
      g.fillStyle = css("--ink");
      g.fillText(`${l.label}`, x0, y);
      const note = `best ${l.max.toFixed(2)}`, tw = g.measureText(l.label).width;
      g.fillStyle = css("--faint");
      g.fillText(w < 420 ? note : `${l.docs.length} cards, ${note}`, x0 + tw + 14, y);
      const cur = now ? now.cursors[i] : 0;
      if (cur < l.docs.length) {
        const x = X(l.docs[cur]);
        g.fillStyle = css("--red");
        g.beginPath();
        g.moveTo(x, base + 1);
        g.lineTo(x - 5, base + 11);
        g.lineTo(x + 5, base + 11);
        g.fill();
      }
    });
    const bottom = TOP + ls.length * ROW;
    if (now && (now.kind === "pivot" || now.kind === "score")) {
      const x = X(now.kind === "pivot" ? now.pivotDoc : now.doc);
      g.strokeStyle = css("--red");
      g.setLineDash(now.kind === "pivot" ? [4, 3] : []);
      g.beginPath();
      g.moveTo(x, TOP);
      g.lineTo(x, bottom);
      g.stroke();
      g.setLineDash([]);
    }
    if (now && now.kind === "skip") {
      const a = X(now.from), b = X(now.to);
      g.fillStyle = "rgba(199,154,61,.3)";
      g.fillRect(a, TOP, Math.max(2, b - a), bottom - TOP);
    }
    g.fillStyle = css("--faint");
    g.font = `13px ${TYPE}`;
    g.textBaseline = "top";
    g.textAlign = "left";
    g.fillText("card 0", x0, bottom + 8);
    g.textAlign = "right";
    g.fillText(`card ${n - 1}`, w - 4, bottom + 8);
    g.textAlign = "left";
    if (!ls.length) g.fillText("Type one or more words that occur in the library.", x0, TOP);
  });
  const player = new Player(0, 14, () => { fig.redraw(); tell(); });

  // What has been read and scored after the first t events.
  function replay(t: number): { read: boolean[][]; scored: Set<number>; count: number; skips: number } {
    const read = ls.map((l) => l.blockMax.map(() => false)), scored = new Set<number>();
    let count = 0, skips = 0;
    const touch = (cur: number[]): void => cur.forEach((x, i) => { if (x < ls[i].docs.length) read[i][Math.floor(x / BLOCK)] = true; });
    if (ls.length) touch(ls.map(() => 0));
    for (let j = 0; j < t; j++) {
      const e = ev[j];
      touch(e.cursors);
      if (e.kind === "score") { scored.add(e.doc); count++; }
      if (e.kind === "skip") skips++;
    }
    return { read, scored, count, skips };
  }

  function tell(): void {
    const e = ev[player.at - 1], st = replay(player.at);
    const bound = (x: number): string => (x < 0 ? "none yet" : x.toFixed(3));
    let t = "Press Play, or step through. Each bar is a block of " + BLOCK + " postings, as tall as the best score inside it.";
    if (e?.kind === "pivot") t = `Sorted by position, the lists up to “${ls[e.pivotList].label}” could reach ${e.bound.toFixed(3)} together, which beats the threshold (${bound(e.threshold)}). Card ${e.pivotDoc} is the first that could get in.`;
    if (e?.kind === "skip") t = `But inside these blocks the best total is only ${e.bound.toFixed(3)}, not above ${bound(e.threshold)}. Everything up to ${e.to === Infinity ? "the end" : "card " + e.to} is skipped without reading it.`;
    if (e?.kind === "jump") t = `“${ls[e.list].label}” jumps from card ${e.from} to card ${e.to} or later: no earlier card can matter.`;
    if (e?.kind === "score") t = `Card ${e.doc} is scored in full: ${e.score.toFixed(3)}. ${e.entered ? `It enters the top ${k}; the threshold is now ${bound(e.threshold)}.` : "It does not get in."}`;
    if (e?.kind === "done") t = `No remaining card can beat ${bound(e.threshold)}. ${hitsText}`;
    say.textContent = t;
    const blocks = st.read.flat(), read = blocks.filter(Boolean).length;
    facts.replaceChildren(h("dt", {}, "cards scored"), h("dd", {}, `${st.count} of ${matches} that match`), h("dt", {}, "blocks read"), h("dd", {}, `${read} of ${blocks.length}`),
      h("dt", {}, "block skips"), h("dd", {}, String(st.skips)), h("dt", {}, "threshold"), h("dd", {}, bound(e ? e.threshold : -1)));
  }

  function build(): void {
    const seen = new Set<string>();
    const terms = analyze(input.value).map((t) => t.term).filter((t) => c.field("body").terms.has(t) && !seen.has(t) && seen.add(t)).slice(0, 6);
    ls = lists(c, terms.map((term) => ({ field: "body", term })), "bm25");
    const r = blockMaxWand(ls, k, useBlocks);
    ev = ls.length ? r.events : [];
    scoredTotal = r.scored;
    matches = new Set(ls.flatMap((l) => l.docs)).size;
    hitsText = `${scoredTotal} of ${matches} matching cards were scored; the top ${k} is exactly what scoring all of them gives.`;
    player.reset(ev.length, Math.floor(ev.length * 0.6));
  }
  const el = h("div", {},
    h("div", { class: "intro" }, h("h2", {}, "How most cards are never looked at"), h("p", {}, "To find the best few cards the engine keeps a threshold: the worst score among the best so far. Any stretch of the lists whose best possible total is no higher can be skipped, and the answer stays exact.")),
    h("div", { class: "controls" }, h("label", { class: "grow" }, "Words", input), h("label", {}, "Keep the best", kSel), mode),
    h("div", { class: "cols" },
      h("div", { class: "card plain" }, h("ul", { class: "legend" }, li("rgba(44,61,115,.28)", "block read"), li("rgba(120,110,90,.13)", "block not read"), li("rgba(199,154,61,.4)", "skipped now"), li("#a8322a", "scored card")), h("figure", { class: "figure" }, fig.el), player.bar),
      h("div", { class: "card plain" }, h("h3", {}, "What just happened"), say, facts)));
  build();
  return el;
}

export function li(color: string, text: string): HTMLElement {
  return h("li", {}, h("i", { style: `background:${color}` }), text);
}
