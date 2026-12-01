// Segments being flushed and merged.
import { Segments } from "../engine/segments.ts";
import { Rng } from "../engine/rng.ts";
import { canvas, css, h, TYPE } from "./dom.ts";
import { li } from "./skipping.ts";

export function segmentsView(): HTMLElement {
  let sg = new Segments(4, 8), r = new Rng(3), log: string[] = [], timer = 0, fresh = -1;
  const say = h("div", { "aria-live": "polite" }), facts = h("dl", { class: "facts" });
  const HUES = ["#2c3d73", "#3c6b48", "#704822", "#8a5a7a", "#51707c", "#93692a"];
  const fig = canvas(() => 320, "Segments as stacks of cards; tall stacks hold more documents", (g, w, ht) => {
    const floor = ht - 34, max = Math.max(48, ...sg.list.map((s) => s.docs.length), sg.buffer.length);
    const slots = Math.max(5, sg.list.length + 1), gap = 8, bw = Math.min(90, (w - 12) / slots - gap);
    g.strokeStyle = css("--rule");
    g.beginPath();
    g.moveTo(0, floor + 0.5);
    g.lineTo(w, floor + 0.5);
    g.stroke();
    g.font = `13px ${TYPE}`;
    g.textAlign = "center";
    g.textBaseline = "top";
    sg.list.forEach((s, i) => {
      const x = 6 + i * (bw + gap), ht1 = Math.max(6, (s.docs.length / max) * (floor - 34)), per = ht1 / s.docs.length;
      g.fillStyle = HUES[s.id % HUES.length];
      g.fillRect(x, floor - ht1, bw, ht1);
      s.docs.forEach((d, j) => {
        if (s.dead.has(d)) { g.fillStyle = "#f0d9b0"; g.fillRect(x + 2, floor - (j + 1) * per, bw - 4, Math.max(1.5, per - 0.5)); }
        else if (per > 3) { g.fillStyle = "rgba(255,255,255,.22)"; g.fillRect(x, floor - (j + 1) * per, bw, 1); }
      });
      if (s.id === fresh) { g.strokeStyle = css("--red"); g.lineWidth = 3; g.strokeRect(x - 1.5, floor - ht1 - 1.5, bw + 3, ht1 + 3); g.lineWidth = 1; }
      g.fillStyle = css("--ink");
      g.fillText(String(s.docs.length - s.dead.size), x + bw / 2, floor + 6);
      if (bw > 34) g.fillText(`no. ${s.id}`, x + bw / 2, floor - ht1 - 20);
    });
    const x = 6 + sg.list.length * (bw + gap), hb = Math.max(2, (sg.buffer.length / max) * (floor - 34));
    g.setLineDash([4, 3]);
    g.strokeStyle = css("--red");
    g.strokeRect(x + 0.5, floor - hb, bw, hb);
    g.setLineDash([]);
    g.fillStyle = css("--red");
    g.fillText(String(sg.buffer.length), x + bw / 2, floor + 6);
    if (bw > 48) g.fillText("buffer", x + bw / 2, floor - hb - 20);
  });
  function note(t: string): void {
    log.unshift(t);
    log = log.slice(0, 6);
    draw();
  }
  function draw(): void {
    fig.redraw();
    say.replaceChildren(...log.map((t) => h("p", { class: "status", style: "margin-bottom:6px" }, t)));
    const dead = sg.list.reduce((a, s) => a + s.dead.size, 0);
    facts.replaceChildren(h("dt", {}, "live cards"), h("dd", {}, String(sg.live().length)), h("dt", {}, "segments"), h("dd", {}, String(sg.list.length)), h("dt", {}, "deleted, still stored"), h("dd", {}, String(dead)),
      h("dt", {}, "cards written"), h("dd", {}, `${sg.written}${sg.nextDoc ? ` (${(sg.written / sg.nextDoc).toFixed(2)} per card added)` : ""}`));
  }
  const flush = (n: number): void => {
    sg.add(n);
    const s = sg.flush()!;
    fresh = s.id;
    note(`${s.docs.length} cards were written as segment ${s.id}. Segments never change afterwards.`);
  };
  const merge = (): boolean => {
    const m = sg.merge();
    if (!m) return false;
    fresh = m.output;
    note(`Segments ${m.inputs.join(", ")} became segment ${m.output}${m.dropped ? `, leaving out ${m.dropped} deleted cards` : ""}. Order is kept, so ties in scores stay put.`);
    return true;
  };
  const erase = (n: number): void => {
    const live = sg.live();
    for (let i = 0; i < n && live.length; i++) sg.erase(live.splice(r.below(live.length), 1)[0]);
    fresh = -1;
    note(`${n} cards were marked as deleted (pale stripes). They are hidden at once and dropped at the next merge.`);
  };
  const auto = h("button", { class: "btn", type: "button", click: () => {
    if (timer) { window.clearInterval(timer); timer = 0; auto.textContent = "Run"; return; }
    auto.textContent = "Pause";
    timer = window.setInterval(() => {
      if (!auto.isConnected) { window.clearInterval(timer); timer = 0; return; }
      if (!merge()) { if (r.unit() < 0.2) erase(5); else flush(8 + r.below(9)); }
      if (sg.nextDoc > 900) auto.click();
    }, 700);
  } }, "Run");
  const el = h("div", {},
    h("div", { class: "intro" }, h("h2", {}, "How an index grows"), h("p", {}, "New cards gather in a buffer, then are written as a segment that never changes. When four neighbours of similar size have piled up, they are rewritten as one. A reader holding the old segments goes on seeing them.")),
    h("div", { class: "controls" }, auto,
      h("button", { class: "btn quiet", type: "button", click: () => flush(12) }, "Add 12 cards"),
      h("button", { class: "btn quiet", type: "button", click: () => { if (!merge()) note("Nothing is ready: no four neighbours of one size yet."); } }, "Merge"),
      h("button", { class: "btn quiet", type: "button", click: () => erase(5) }, "Delete 5"),
      h("button", { class: "btn quiet", type: "button", click: () => { sg = new Segments(4, 8); r = new Rng(3); log = []; start(); } }, "Start over")),
    h("div", { class: "cols" },
      h("div", { class: "card plain" }, h("ul", { class: "legend" }, li("#51707c", "segment"), li("#f0d9b0", "deleted"), li("#f7f0dc", "buffer (dashed)")), h("figure", { class: "figure" }, fig.el)),
      h("div", { class: "card plain" }, h("h3", {}, "Journal"), say, h("h3", { style: "margin-top:12px" }, "Tally"), facts)));
  function start(): void {
    for (let i = 0; i < 7; i++) { flush(8 + r.below(9)); while (merge()) { /* settle */ } }
    for (let i = 0; i < 3; i++) flush(8 + r.below(9));
    erase(5);
    sg.add(5);
    draw();
  }
  start();
  return el;
}
