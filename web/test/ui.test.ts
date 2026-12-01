// Every drawer is built, driven and redrawn without a browser, at phone and desktop widths.
import assert from "node:assert/strict";
import { readFileSync, writeFileSync } from "node:fs";
import test from "node:test";
import { Catalogue } from "../src/engine/index.ts";
import { makeLibrary } from "../src/engine/library.ts";
import { El, install, toSvg } from "./dom-shim.ts";

install(readFileSync(new URL("../public/style.css", import.meta.url), "utf8"));
const { cardsView } = await import("../src/ui/cards.ts");
const { modelsView } = await import("../src/ui/models.ts");
const { neighboursView } = await import("../src/ui/neighbours.ts");
const { segmentsView } = await import("../src/ui/segments.ts");
const { skippingView } = await import("../src/ui/skipping.ts");
const { wordsView } = await import("../src/ui/words.ts");
const views = { cards: cardsView, skipping: skippingView, words: wordsView, neighbours: neighboursView, segments: segmentsView, models: modelsView } as Record<string, (c: Catalogue) => unknown>;
const catalogue = new Catalogue(makeLibrary(600, 11));
const OUT = process.env.FIGURES ?? "";

function checkCanvas(c: El, name: string): void {
  const ink = c.calls.filter((k) => ["fill", "stroke", "fillRect", "strokeRect", "fillText"].includes(k.op));
  assert.ok(ink.length > 10, `${name} drew ${ink.length} things`);
  for (const k of c.calls) {
    if (k.op === "fillText") {
      const size = parseFloat(k.font), w = String(k.args[0]).length * size * 0.6, x = k.args[1] as number;
      const a = k.align === "center" ? x - w / 2 : k.align === "right" ? x - w : x;
      assert.ok(a >= -1 && a + w <= c.width + 1, `${name}: "${k.args[0]}" spans ${a.toFixed(0)}..${(a + w).toFixed(0)} of ${c.width}`);
      assert.ok(size >= 12, `${name}: text at ${size}px`);
    }
    if (k.op === "arc" || k.op === "moveTo" || k.op === "lineTo")
      assert.ok(Number.isFinite(k.args[0]) && Number.isFinite(k.args[1]) && k.args[0] > -12 && k.args[0] < c.width + 12 && k.args[1] > -12 && k.args[1] < c.height + 12, `${name}: ${k.op} ${k.args}`);
  }
}

for (const width of [303, 343, 620])
  for (const [name, make] of Object.entries(views))
    test(`${name} at ${width}px`, () => {
      El.width = width;
      const el = make(catalogue) as El;
      El.root.replaceChildren(el);
      assert.ok(el.textContent.length > 200);
      const canvases = el.querySelectorAll("canvas");
      for (const c of canvases) {
        c.calls = [];
        c.dispatchEvent({ type: "redraw" });
        checkCanvas(c, name);
        assert.ok(c.attrs["aria-label"].length > 10);
        if (OUT) writeFileSync(`${OUT}/${name}-${width}.svg`, toSvg(c));
      }
      if (name !== "cards") assert.equal(canvases.length, 1);
      // Press everything, type into everything, and redraw.
      for (const b of el.querySelectorAll("button")) { b.click(); if (b.textContent === "Pause") b.click(); }
      for (const i of el.querySelectorAll("input")) {
        for (const v of i.attrs.type === "range" ? ["0", "3", "9999"] : ["", "zzz", "storm clock", "+(", "a*"]) { i.value = v; i.dispatchEvent({ type: "input" }); }
      }
      for (const s of el.querySelectorAll("select"))
        for (const o of s.querySelectorAll("option")) { s.value = o.attrs.value; s.dispatchEvent({ type: "change" }); }
      for (const c of canvases) {
        c.dispatchEvent({ type: "click", clientX: 100, clientY: 90 } as never);
        c.dispatchEvent({ type: "keydown", key: "ArrowLeft" } as never);
      }
      for (const b of el.querySelectorAll("button")) if (b.textContent === "Pause") b.click();
      const label = (e: El): boolean => e.tag !== "button" || e.textContent.trim().length > 0;
      assert.ok(el.all(() => true).every(label));
      El.root.replaceChildren();
    });

test("steppers follow the clock, not the frame rate", async () => {
  El.width = 343;
  const el = views.skipping(catalogue) as El;
  El.root.replaceChildren(el);
  const range = el.querySelectorAll("input").find((i) => i.attrs.type === "range")!;
  range.value = "0";
  range.dispatchEvent({ type: "input" });
  el.querySelectorAll("button").find((b) => b.textContent === "Play")!.click();
  // Block the event loop: a throttled tab would lose these ticks, the position must not.
  const until = performance.now() + 400;
  while (performance.now() < until) { /* busy */ }
  await new Promise((r) => setTimeout(r, 120));
  assert.ok(+range.value >= 5, `position ${range.value}`);
  el.querySelectorAll("button").find((b) => b.textContent === "Pause")?.click();
  El.root.replaceChildren();
});
