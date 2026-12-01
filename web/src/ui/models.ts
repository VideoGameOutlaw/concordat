// The same query under six ranking models, drawn as a bump chart.
import { MODELS, parse, QueryError, type Catalogue, type Node as QueryNode } from "../engine/index.ts";
import { canvas, css, h, TYPE } from "./dom.ts";

const SHORT: Record<string, string> = { bm25: "BM25", tfidf: "TF-IDF", dirichlet: "LM Dir.", jm: "LM J-M", inl2: "InL2", pl2: "PL2" };
// Golden-angle hues, so any number of cards get distinct colours.
const color = (i: number): string => `hsl(${(8 + i * 137.5) % 360} ${48 - (i % 3) * 8}% ${[36, 46, 28][i % 3]}%)`;

export function modelsView(c: Catalogue): HTMLElement {
  const TOP = 8;
  let runs: number[][] = [], chosen = -1, full: Map<number, number>[] = [];
  const input = h("input", { type: "search", value: "pendulum clock tower", autocomplete: "off", spellcheck: "false", input: () => build() });
  const error = h("p", { class: "error", role: "alert" }), table = h("div"), detail = h("div");
  const hue = new Map<number, string>();
  const fig = canvas((w) => (w < 500 ? 400 : 430), "Rank of each card under six models", (g, w, ht) => {
    const small = w < 520, left = small ? 24 : 34, X = (m: number): number => left + ((w - left - 24) * (m + 0.5)) / MODELS.length, Y = (k: number): number => 46 + ((ht - 58) * (k + 0.5)) / TOP;
    g.font = `${small ? 12 : 14}px ${TYPE}`;
    g.textAlign = "center";
    g.textBaseline = "middle";
    g.fillStyle = css("--ink");
    MODELS.forEach((m, i) => {
      const words = SHORT[m].split(" ");
      words.forEach((t, k) => g.fillText(t, X(i), 14 + k * 15));
    });
    g.fillStyle = css("--faint");
    for (let k = 0; k < TOP; k++) g.fillText(String(k + 1), 12, Y(k));
    for (const doc of hue.keys()) {
      g.strokeStyle = hue.get(doc)!;
      for (let m = 0; m < MODELS.length; m++) {
        const k = runs[m].indexOf(doc);
        if (k < 0) continue;
        const on = chosen < 0 || chosen === doc;
        g.globalAlpha = on ? 1 : 0.22;
        if (m + 1 < MODELS.length) {
          const n = runs[m + 1].indexOf(doc);
          g.lineWidth = chosen === doc ? 5 : 2.5;
          g.beginPath();
          g.moveTo(X(m), Y(k));
          if (n >= 0) g.bezierCurveTo(X(m) + (X(m + 1) - X(m)) / 2, Y(k), X(m) + (X(m + 1) - X(m)) / 2, Y(n), X(m + 1), Y(n));
          else g.lineTo(X(m) + (X(m + 1) - X(m)) * 0.3, Y(k) + 12);
          g.stroke();
        }
        g.fillStyle = hue.get(doc)!;
        g.beginPath();
        g.arc(X(m), Y(k), small ? 8 : 10, 0, 7);
        g.fill();
        g.globalAlpha = 1;
      }
    }
  });
  // Kendall's tau over the matching cards of two models.
  function tau(a: Map<number, number>, b: Map<number, number>): number {
    const ids = [...a.keys()];
    let s = 0, n = 0;
    for (let i = 0; i < ids.length; i++)
      for (let j = i + 1; j < ids.length; j++) {
        const x = Math.sign(a.get(ids[i])! - a.get(ids[j])!), y = Math.sign(b.get(ids[i])! - b.get(ids[j])!);
        s += x * y;
        n++;
      }
    return n ? s / n : 1;
  }
  function build(): void {
    error.textContent = "";
    let q: QueryNode;
    try { q = parse(input.value); } catch (e) {
      if (!(e instanceof QueryError)) throw e;
      error.textContent = `${e.message}\n${input.value}\n${" ".repeat(e.pos)}^`;
      return;
    }
    full = MODELS.map((m) => c.evaluate(q, m));
    runs = MODELS.map((m) => c.search(q, m, TOP).hits.map((x) => x.doc));
    hue.clear();
    for (const run of runs) for (const d of run) if (!hue.has(d)) hue.set(d, color(hue.size));
    chosen = -1;
    const base = runs[0];
    table.replaceChildren(h("h3", {}, "Agreement with BM25"), h("div", { class: "scroll" }, h("table", {}, h("thead", {}, h("tr", {}, h("th", {}, "model"), h("th", { class: "n" }, `top ${TOP} shared`), h("th", { class: "n" }, "Kendall tau"))),
      h("tbody", {}, ...MODELS.map((m, i) => h("tr", {}, h("td", {}, SHORT[m]), h("td", { class: "n" }, String(runs[i].filter((d) => base.includes(d)).length)), h("td", { class: "n" }, tau(full[0], full[i]).toFixed(2))))))));
    const pick = h("div", { class: "bars", style: "grid-template-columns:20px 1fr auto" });
    for (const [d, tint] of hue) {
      const ranks = runs.map((run) => run.indexOf(d)).filter((k) => k >= 0);
      pick.append(h("i", { style: `background:${tint}` }), h("button", { type: "button", "aria-pressed": "false", click: (e) => {
        chosen = chosen === d ? -1 : d;
        pick.querySelectorAll("button").forEach((b) => b.setAttribute("aria-pressed", String(b === e.currentTarget && chosen === d)));
        fig.redraw();
      } }, c.docs[d].title), h("span", {}, `${ranks.length} of 6`));
    }
    detail.replaceChildren(h("h3", {}, `In someone's top ${TOP}`), hue.size ? pick : h("p", { class: "status" }, "No card matches."));
    fig.redraw();
  }
  const el = h("div", {},
    h("div", { class: "intro" }, h("h2", {}, "Six opinions about the same words"), h("p", {}, "Every model sees the same counts: how often a word occurs in a card, how long the card is, how common the word is. They weigh them differently. Choose a card to follow its rank from model to model.")),
    h("div", { class: "controls" }, h("label", { class: "grow" }, "Query", input)), error,
    h("div", { class: "cols" }, h("div", { class: "card plain" }, h("figure", { class: "figure", style: "margin:0" }, fig.el)), h("div", {}, h("div", { class: "card plain" }, detail), h("div", { class: "card plain" }, table))));
  build();
  return el;
}
