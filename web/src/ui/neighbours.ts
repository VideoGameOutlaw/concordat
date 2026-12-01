// An HNSW walk over points in the plane.
import { Hnsw, type Near, type Point, type Visit } from "../engine/hnsw.ts";
import { Rng } from "../engine/rng.ts";
import { canvas, css, h, Player } from "./dom.ts";
import { li } from "./skipping.ts";

export function neighboursView(): HTMLElement {
  let q: Point = [0.62, 0.4], ef = 8, log: Visit[] = [], result: Near[] = [], exact: Near[] = [];
  const g0 = new Hnsw(4, 24, 9), r = new Rng(21), K = 5;
  const centres: Point[] = Array.from({ length: 7 }, () => [0.12 + 0.76 * r.unit(), 0.12 + 0.76 * r.unit()]);
  while (g0.points.length < 260) {
    const c = centres[r.below(7)], p: Point = r.unit() < 0.3 ? [r.unit(), r.unit()] : [c[0] + r.normal() * 0.075, c[1] + r.normal() * 0.075];
    if (p[0] > 0.02 && p[0] < 0.98 && p[1] > 0.02 && p[1] < 0.98) g0.add(p);
  }
  const say = h("p", { class: "status" }), facts = h("dl", { class: "facts" });

  const fig = canvas((w) => Math.min(560, Math.max(300, w * 0.72)), "Points joined by graph links. Arrow keys move the query.", (g, w, ht) => {
    const X = (p: Point): number => 8 + p[0] * (w - 16), Y = (p: Point): number => 8 + p[1] * (ht - 16);
    const now = log[player.at - 1], level = now ? now.level : log[0].level;
    g.lineWidth = 1;
    g0.links.forEach((ls, id) => {
      if (ls.length <= level) return;
      for (const n of ls[level]) {
        g.strokeStyle = level ? "rgba(112,72,34,.5)" : "rgba(103,92,76,.28)";
        g.beginPath();
        g.moveTo(X(g0.points[id]), Y(g0.points[id]));
        g.lineTo(X(g0.points[n]), Y(g0.points[n]));
        g.stroke();
      }
    });
    const seen = new Map<number, Visit>();
    for (const v of log.slice(0, player.at)) seen.set(v.id, v);
    for (const v of log.slice(0, player.at)) {
      if (!v.kept || v.from === v.id) continue;
      g.strokeStyle = css("--stamp");
      g.lineWidth = 2;
      g.beginPath();
      g.moveTo(X(g0.points[v.from]), Y(g0.points[v.from]));
      g.lineTo(X(g0.points[v.id]), Y(g0.points[v.id]));
      g.stroke();
    }
    const done = player.at >= log.length, best = new Set(done ? result.map((x) => x.id) : []);
    g0.points.forEach((p, id) => {
      const v = seen.get(id), up = g0.level[id] >= level;
      g.beginPath();
      g.arc(X(p), Y(p), best.has(id) ? 7 : v ? 5 : up && level ? 4.5 : 3, 0, 7);
      g.fillStyle = best.has(id) ? css("--green") : v ? (v.kept ? css("--stamp") : "#8d94ad") : up ? (level ? css("--oak") : "#a59a82") : "#ded3b5";
      g.fill();
    });
    if (done) for (const e of exact) {
      if (best.has(e.id)) continue;
      g.strokeStyle = css("--red");
      g.lineWidth = 2;
      g.beginPath();
      g.arc(X(g0.points[e.id]), Y(g0.points[e.id]), 8, 0, 7);
      g.stroke();
    }
    g.strokeStyle = css("--red");
    g.lineWidth = 2.5;
    const x = X(q), y = Y(q);
    g.beginPath();
    g.moveTo(x - 6, y - 6); g.lineTo(x + 6, y + 6); g.moveTo(x + 6, y - 6); g.lineTo(x - 6, y + 6);
    g.stroke();
  });
  const player = new Player(0, 16, () => { fig.redraw(); tell(); });
  function tell(): void {
    const v = log[player.at - 1];
    if (!v) say.textContent = `The walk starts at the entry point, on level ${log[0].level}, where only a few points are linked.`;
    else if (player.at >= log.length) {
      const hit = exact.filter((e) => result.some((x) => x.id === e.id)).length;
      say.textContent = `Finished. ${hit} of the true ${K} nearest were found${hit < K ? "; the missed ones are ringed in red. A wider search would find more" : ""}.`;
    } else say.textContent = `Level ${v.level}: point ${v.id} is ${Math.sqrt(v.d).toFixed(3)} away. ${v.kept ? "It is worth keeping, so its own links will be tried." : "It is farther than everything kept, so it is ignored."}`;
    facts.replaceChildren(h("dt", {}, "points"), h("dd", {}, String(g0.points.length)), h("dt", {}, "distances measured"), h("dd", {}, `${player.at} of ${log.length}`), h("dt", {}, "levels"), h("dd", {}, String(g0.level[g0.entry] + 1)),
      h("dt", {}, "recall of this search"), h("dd", {}, `${exact.filter((e) => result.some((x) => x.id === e.id)).length} of ${K}`));
  }
  function build(at: number | null = null): void {
    ({ log, result } = g0.search(q, K, ef));
    exact = g0.exact(q, K);
    player.reset(log.length, at ?? log.length);
  }
  fig.el.tabIndex = 0;
  fig.el.style.cursor = "crosshair";
  fig.el.addEventListener("click", (e) => {
    const b = fig.el.getBoundingClientRect();
    q = [Math.min(1, Math.max(0, (e.clientX - b.left - 8) / (b.width - 16))), Math.min(1, Math.max(0, (e.clientY - b.top - 8) / (b.height - 16)))];
    build();
  });
  fig.el.addEventListener("keydown", (e) => {
    const d: Record<string, Point> = { ArrowLeft: [-0.02, 0], ArrowRight: [0.02, 0], ArrowUp: [0, -0.02], ArrowDown: [0, 0.02] };
    const m = d[e.key];
    if (!m) return;
    e.preventDefault();
    q = [Math.min(1, Math.max(0, q[0] + m[0])), Math.min(1, Math.max(0, q[1] + m[1]))];
    build();
  });
  const efIn = h("select", { change: () => { ef = +efIn.value; build(); } }, ...[5, 8, 16, 40].map((n) => h("option", n === 8 ? { value: String(n), selected: true } : { value: String(n) }, String(n))));
  const el = h("div", {},
    h("div", { class: "intro" }, h("h2", {}, "Nearest, by asking the neighbours"), h("p", {}, "Each point keeps a few links to others. A search enters on a sparse upper level, hops towards the query, drops a level and repeats. Click anywhere to ask from there, or focus the picture and use the arrow keys.")),
    h("div", { class: "controls" }, h("label", {}, "Candidates kept", efIn), h("button", { class: "btn quiet", type: "button", click: () => { q = [r.unit(), r.unit()]; build(0); player.toggle(); } }, "Random query, from the start")),
    h("div", { class: "cols" },
      h("div", { class: "card plain" }, h("ul", { class: "legend" }, li("#a8322a", "query"), li("#2c3d73", "followed"), li("#8d94ad", "measured, dropped"), li("#3c6b48", "answer"), li("#704822", "on this level")), h("figure", { class: "figure" }, fig.el), player.bar),
      h("div", { class: "card plain" }, h("h3", {}, "The walk"), say, facts)));
  build();
  return el;
}
