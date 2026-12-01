import { Catalogue } from "../engine/index.ts";
import { makeLibrary } from "../engine/library.ts";
import { h } from "./dom.ts";
import { cardsView } from "./cards.ts";
import { modelsView } from "./models.ts";
import { neighboursView } from "./neighbours.ts";
import { segmentsView } from "./segments.ts";
import { skippingView } from "./skipping.ts";
import { wordsView } from "./words.ts";

export interface View {
  id: string;
  label: string;
  make: (c: Catalogue) => HTMLElement;
}

const VIEWS: View[] = [
  { id: "cards", label: "Cards", make: cardsView },
  { id: "skipping", label: "Skipping", make: skippingView },
  { id: "words", label: "Words", make: wordsView },
  { id: "neighbours", label: "Near", make: neighboursView },
  { id: "segments", label: "Merging", make: segmentsView },
  { id: "models", label: "Models", make: modelsView },
];

const catalogue = new Catalogue(makeLibrary(600, 11));
const main = document.getElementById("view")!;
const tabs = document.querySelector(".cabinet")!;

const buttons = VIEWS.map((v, i) =>
  h("button", {
    type: "button", role: "tab", id: "tab-" + v.id, "aria-controls": "view", "aria-selected": "false", tabindex: "-1",
    click: () => open(i),
    keydown: (e) => {
      const k = (e as KeyboardEvent).key, n = VIEWS.length;
      const to = k === "ArrowRight" || k === "ArrowDown" ? (i + 1) % n : k === "ArrowLeft" || k === "ArrowUp" ? (i + n - 1) % n : k === "Home" ? 0 : k === "End" ? n - 1 : -1;
      if (to < 0) return;
      e.preventDefault();
      open(to);
      buttons[to].focus();
    },
  }, h("span", {}, v.label)));
tabs.append(...buttons);

let current = -1;
function open(i: number, push = true): void {
  if (i === current) return;
  current = i;
  buttons.forEach((b, k) => { b.setAttribute("aria-selected", String(k === i)); b.tabIndex = k === i ? 0 : -1; });
  main.setAttribute("role", "tabpanel");
  main.setAttribute("aria-labelledby", "tab-" + VIEWS[i].id);
  main.replaceChildren(VIEWS[i].make(catalogue));
  // Drawn now rather than in an animation frame: a background tab may not get one.
  for (const c of main.querySelectorAll("canvas")) c.dispatchEvent(new Event("redraw"));
  if (push) history.replaceState(null, "", "#" + VIEWS[i].id);
}

function fromHash(): void {
  const i = VIEWS.findIndex((v) => "#" + v.id === location.hash);
  open(Math.max(0, i), false);
}
window.addEventListener("hashchange", () => { if (VIEWS.some((v) => "#" + v.id === location.hash)) fromHash(); });
fromHash();
