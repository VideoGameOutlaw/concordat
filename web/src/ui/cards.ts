// Search: ranked cards with highlights, facets and a term-by-term account of one score.
import { analyze } from "../engine/text.ts";
import { MODELS, parse, QueryError, type Catalogue, type Doc, type Model, type Node as QueryNode } from "../engine/index.ts";
import { h, s } from "./dom.ts";

const MODEL_NAMES: Record<Model, string> = { bm25: "BM25", tfidf: "TF-IDF", dirichlet: "Dirichlet", jm: "Jelinek-Mercer", inl2: "DFR InL2", pl2: "DFR PL2" };

export function modelSelect(onChange: (m: Model) => void): HTMLSelectElement {
  const sel = h("select", { change: () => onChange(sel.value as Model) }, ...MODELS.map((m) => h("option", { value: m }, MODEL_NAMES[m])));
  return sel;
}

function marked(text: string, pos: Set<number>): (Node | string)[] {
  const out: (Node | string)[] = [];
  let at = 0;
  for (const t of analyze(text)) {
    if (!pos.has(t.pos)) continue;
    out.push(text.slice(at, t.begin), h("mark", {}, text.slice(t.begin, t.end)));
    at = t.end;
  }
  out.push(text.slice(at));
  return out;
}

// The window of about `width` characters holding the most marks.
function excerpt(text: string, pos: Set<number>, width: number): { text: string; pos: Set<number> } {
  const toks = analyze(text);
  let best = 0, score = -1, end = 0;
  for (let i = 0, j = 0; i < toks.length; i++) {
    j = Math.max(i, j);
    while (j + 1 < toks.length && toks[j + 1].end - toks[i].begin <= width) j++;
    let n = 0;
    for (let k = i; k <= j; k++) if (pos.has(toks[k].pos)) n++;
    if (n > score) { score = n; best = i; end = j; }
  }
  if (!toks.length) return { text, pos };
  const b = best === 0 ? 0 : toks[best].begin, e = end === toks.length - 1 ? text.length : toks[end].end;
  const shifted = new Set([...pos].filter((p) => p >= toks[best].pos && p <= toks[end].pos).map((p) => p - toks[best].pos));
  // A leading or trailing ellipsis holds no word, so positions inside the excerpt are unchanged.
  return { text: (b ? "… " : "") + text.slice(b, e) + (e < text.length ? " …" : ""), pos: shifted };
}

export function cardsView(c: Catalogue): HTMLElement {
  let model: Model = "bm25", chosen = 0;
  const input = h("input", { type: "search", value: "storm tide harbour", autocomplete: "off", spellcheck: "false", input: () => run() });
  const error = h("p", { class: "error", role: "alert" }), status = h("p", { class: "status", "aria-live": "polite" });
  const list = h("ol", { class: "hits" }), why = h("div"), facets = h("div");
  const sample = (q: string): HTMLElement => h("li", {}, h("button", { class: "btn quiet", type: "button", click: () => { input.value = q; run(); } }, q));

  function explain(node: QueryNode, hit: { doc: number; score: number }): void {
    const parts = c.explain(node, model, hit.doc).sort((a, b) => b.value - a.value), top = Math.max(...parts.map((p) => p.value), 1e-9);
    const total = parts.reduce((a, p) => a + p.value, 0);
    const bars = h("div", { class: "bars" });
    for (const p of parts) bars.append(h("span", {}, p.label), h("i", { class: "red", style: `width:${(100 * p.value) / top}%` }), h("span", {}, p.value.toFixed(3)));
    const rows = parts.filter((p) => p.tf > 0).map((p) => h("tr", {}, h("td", {}, p.label), h("td", { class: "n" }, String(p.tf)), h("td", { class: "n" }, p.df ? String(p.df) : "–"), h("td", { class: "n" }, String(p.len))));
    why.replaceChildren(
      h("h3", {}, `Why card ${c.docs[hit.doc].id} scores ${hit.score.toFixed(3)}`), bars,
      rows.length ? h("div", { class: "scroll" }, h("table", {}, h("thead", {}, h("tr", {}, h("th", {}, "clause"), h("th", { class: "n" }, "here"), h("th", { class: "n" }, "cards"), h("th", { class: "n" }, "length"))), h("tbody", {}, ...rows))) : null as unknown as string,
      h("p", { class: "status", style: "margin-top:10px" }, `The parts add up to ${total.toFixed(3)}. “Here” is how often the clause occurs in this field, “cards” how many cards have it.`));
  }

  function showFacets(all: number[]): void {
    const counts = new Map<string, number>(), decades = new Map<number, number>();
    for (const d of all) {
      for (const t of c.docs[d].subject) counts.set(t, (counts.get(t) ?? 0) + 1);
      const y = Math.floor(c.docs[d].year / 20) * 20;
      decades.set(y, (decades.get(y) ?? 0) + 1);
    }
    const rows = [...counts].sort((a, b) => b[1] - a[1] || (a[0] < b[0] ? -1 : 1)), top = Math.max(1, ...counts.values());
    const bars = h("div", { class: "bars" });
    for (const [k, n] of rows) bars.append(h("button", { type: "button", click: () => { input.value = `+(${input.value}) +subject:${k}`; run(); } }, k), h("i", { style: `width:${(100 * n) / top}%` }), h("span", {}, String(n)));
    const W = 300, H = 92, svg = s("svg", { viewBox: `0 0 ${W} ${H}`, role: "img", "aria-label": "Matching cards by year" });
    const peak = Math.max(1, ...decades.values());
    for (let y = 1700, k = 0; y < 2000; y += 20, k++) {
      const n = decades.get(y) ?? 0, bh = (n / peak) * 62;
      svg.append(s("rect", { x: 2 + k * 20, y: 68 - bh, width: 17, height: bh, fill: "#3c6b48" }));
      if (k % 5 === 0) svg.append(s("text", { x: 2 + k * 20, y: 86, "font-size": 13, fill: "#675c4c", "font-family": "Courier New, monospace" }, String(y)));
    }
    svg.append(s("line", { x1: 0, x2: W, y1: 68.5, y2: 68.5, stroke: "#9ab6c6" }));
    facets.replaceChildren(h("h3", {}, "Subjects"), bars, h("h3", {}, "Years"), svg);
  }

  function run(): void {
    error.textContent = "";
    let node: QueryNode;
    try {
      node = parse(input.value);
    } catch (e) {
      if (!(e instanceof QueryError)) throw e;
      error.textContent = `${e.message}\n${input.value}\n${" ".repeat(e.pos)}^`;
      return;
    }
    const { hits, total, all } = c.search(node, model, 12);
    chosen = 0;
    status.textContent = total ? `${total} of ${c.docs.length} cards match. ${hits.length < total ? `The best ${hits.length} are out of the drawer.` : "All are out of the drawer."}` : "No card matches.";
    const buttons = hits.map((hit, i) => {
      const d: Doc = c.docs[hit.doc], ex = excerpt(d.body, c.marks(node, hit.doc, "body"), 170);
      return h("button", { class: "card hit", type: "button", "aria-pressed": String(i === chosen), click: () => {
        chosen = i;
        buttons.forEach((b, k) => b.setAttribute("aria-pressed", String(k === i)));
        explain(node, hit);
      } },
        h("span", { class: "top" }, h("b", {}, ...marked(d.title, c.marks(node, hit.doc, "title"))), h("span", { class: "sc" }, hit.score.toFixed(3))),
        h("span", { class: "by" }, `${d.author[0]}, ${d.year}; ${d.subject.join(" and ")}; ${d.shelf[0]}`),
        h("span", { class: "text" }, ...marked(ex.text, ex.pos)));
    });
    list.replaceChildren(...buttons.map((b) => h("li", {}, b)));
    if (hits.length) explain(node, hits[0]);
    else why.replaceChildren(h("p", { class: "status" }, "Nothing to explain."));
    showFacets(all);
  }

  const sel = modelSelect((m) => { model = m; run(); });
  const el = h("div", {},
    h("div", { class: "intro" }, h("h2", {}, "Look something up"), h("p", {}, "Choose a card to see where its score comes from. The query language: ",
      ...["+must", "-not", '"a phrase"', "pre*", "misspelt~1", "title:word", "subject:tides", "year:[1800 TO 1850]", "AND", "OR", "NOT", "( )"].flatMap((x) => [h("code", {}, x), " "]))),
    h("div", { class: "controls" }, h("label", { class: "grow" }, "Query", input), h("label", {}, "Ranking", sel)),
    h("ul", { class: "chips" }, ...["storm tide harbour", "\"the tower\" clock", "+rivr~1 -flood", "comp* AND survey", "subject:stars year:[1900 TO 1950]"].map(sample)),
    error, status,
    h("div", { class: "cols" }, list, h("div", {}, h("div", { class: "card plain" }, why), h("div", { class: "card plain" }, facets))));
  run();
  return el;
}
