// Small helpers shared by the drawers.

export type Child = Node | string | null;

export function h<K extends keyof HTMLElementTagNameMap>(tag: K, props: Record<string, string | boolean | ((e: Event) => void)> = {}, ...kids: Child[]): HTMLElementTagNameMap[K] {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (typeof v === "function") e.addEventListener(k, v);
    else if (typeof v === "boolean") { if (v) e.setAttribute(k, ""); }
    else e.setAttribute(k, v);
  }
  for (const c of kids) if (c !== null) e.append(c);
  return e;
}

export function s(tag: string, props: Record<string, string | number> = {}, ...kids: (Node | string)[]): SVGElement {
  const e = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [k, v] of Object.entries(props)) e.setAttribute(k, String(v));
  for (const c of kids) e.append(c);
  return e;
}

export function css(name: string): string {
  return getComputedStyle(document.documentElement).getPropertyValue(name).trim();
}

export const TYPE = '"American Typewriter", "Courier Prime", "Courier New", Courier, monospace';

// A canvas that redraws at once when asked (also by a "redraw" event, once it is in the page) and whenever its width changes. draw() receives CSS pixels.
export function canvas(height: (w: number) => number, label: string, draw: (c: CanvasRenderingContext2D, w: number, h: number) => void): { el: HTMLCanvasElement; redraw: () => void } {
  const el = h("canvas", { role: "img", "aria-label": label });
  const redraw = (): void => {
    const w = Math.max(240, el.clientWidth || el.parentElement?.clientWidth || 320), ht = height(w), dpr = Math.min(2, window.devicePixelRatio || 1);
    if (el.width !== Math.round(w * dpr) || el.height !== Math.round(ht * dpr)) {
      el.width = Math.round(w * dpr);
      el.height = Math.round(ht * dpr);
      el.style.height = ht + "px";
    }
    const c = el.getContext("2d")!;
    c.setTransform(dpr, 0, 0, dpr, 0, 0);
    c.clearRect(0, 0, w, ht);
    draw(c, w, ht);
  };
  el.addEventListener("redraw", redraw);
  let seen = 0;
  new ResizeObserver(() => { if (el.clientWidth !== seen) { seen = el.clientWidth; redraw(); } }).observe(el);
  return { el, redraw };
}

// Steps through a fixed number of states by wall-clock time, so a tab throttled to a few frames per second keeps pace.
export class Player {
  at = 0;
  length: number;
  private timer = 0;
  private started = 0;
  private base = 0;
  private perSecond: number;
  private onChange: () => void;
  readonly bar: HTMLElement;
  private play: HTMLButtonElement;
  private range: HTMLInputElement;

  constructor(length: number, perSecond: number, onChange: () => void) {
    this.length = length;
    this.perSecond = perSecond;
    this.onChange = onChange;
    this.play = h("button", { class: "btn", type: "button", click: () => this.toggle() }, "Play");
    this.range = h("input", { type: "range", min: "0", max: String(length), value: "0", "aria-label": "Step", input: () => { this.stop(); this.go(+this.range.value); } });
    this.bar = h("div", { class: "controls" }, this.play,
      h("button", { class: "btn quiet", type: "button", click: () => { this.stop(); this.go(this.at - 1); } }, "Back"),
      h("button", { class: "btn quiet", type: "button", click: () => { this.stop(); this.go(this.at + 1); } }, "Step"),
      h("label", { class: "grow" }, "Position", this.range));
  }
  reset(length: number, at = 0): void {
    this.stop();
    this.length = length;
    this.range.max = String(length);
    this.go(at);
  }
  go(n: number): void {
    this.at = Math.max(0, Math.min(this.length, n));
    this.range.value = String(this.at);
    this.onChange();
  }
  toggle(): void {
    if (this.timer) { this.stop(); return; }
    if (this.at >= this.length) this.at = 0;
    this.base = this.at;
    this.started = performance.now();
    this.play.textContent = "Pause";
    this.timer = window.setInterval(() => {
      if (!this.bar.isConnected) { this.stop(); return; }
      const n = this.base + Math.floor(((performance.now() - this.started) / 1000) * this.perSecond);
      if (n !== this.at) this.go(n);
      if (this.at >= this.length) this.stop();
    }, 40);
  }
  stop(): void {
    if (this.timer) window.clearInterval(this.timer);
    this.timer = 0;
    this.play.textContent = "Play";
  }
}
