// Just enough DOM to run the drawers under node: elements with attributes, children and events, and a canvas whose calls
// are recorded (and can be written out as SVG).

type Listener = (e: any) => void;
export interface Call { op: string; args: any[]; fill: string; stroke: string; font: string; align: string; baseline: string; line: number; alpha: number; dash: number[] }

export class El {
  tag: string;
  attrs: Record<string, string> = {};
  kids: (El | string)[] = [];
  parent: El | null = null;
  on: Record<string, Listener[]> = {};
  style: Record<string, string> = {};
  width = 0;
  height = 0;
  tabIndex = 0;
  className = "";
  value = "";
  calls: Call[] = [];
  static width = 343;
  static root: El;
  constructor(tag: string) { this.tag = tag; }
  get clientWidth(): number { return El.width; }
  get parentElement(): El | null { return this.parent; }
  get isConnected(): boolean { let e: El | null = this; while (e.parent) e = e.parent; return e === El.root; }
  setAttribute(k: string, v: string): void { this.attrs[k] = v; if (k === "value") this.value = v; if (k === "selected" && this.parent) this.parent.value = this.attrs.value; }
  getAttribute(k: string): string | null { return this.attrs[k] ?? null; }
  append(...c: (El | string)[]): void {
    for (const x of c) {
      this.kids.push(x);
      if (x instanceof El) { x.parent = this; if (this.tag === "select" && (this.value === "" || "selected" in x.attrs)) this.value = x.attrs.value; }
    }
  }
  replaceChildren(...c: (El | string)[]): void { for (const k of this.kids) if (k instanceof El) k.parent = null; this.kids = []; this.append(...c.filter((x) => x !== null)); }
  addEventListener(t: string, f: Listener): void { (this.on[t] ??= []).push(f); }
  dispatchEvent(e: { type: string }): void { for (const f of this.on[e.type] ?? []) f({ ...e, currentTarget: this, preventDefault() {} }); }
  click(): void { this.dispatchEvent({ type: "click" }); }
  focus(): void {}
  getBoundingClientRect(): any { return { left: 0, top: 0, width: El.width, height: 200 }; }
  get textContent(): string { return this.kids.map((k) => (typeof k === "string" ? k : k.textContent)).join(""); }
  set textContent(t: string) { this.kids = t === "" ? [] : [t]; }
  all(pred: (e: El) => boolean): El[] { return [...(pred(this) ? [this] : []), ...this.kids.flatMap((k) => (typeof k === "string" ? [] : k.all(pred)))]; }
  querySelectorAll(tag: string): El[] { return this.all((e) => e.tag === tag); }
  getContext(): any {
    const st: any = { fillStyle: "#000", strokeStyle: "#000", font: "10px x", textAlign: "start", textBaseline: "alphabetic", lineWidth: 1, globalAlpha: 1 };
    let dash: number[] = [];
    return new Proxy(st, {
      get: (t, k: string) => {
        if (k in t) return t[k];
        if (k === "measureText") return (s: string) => ({ width: s.length * 0.6 * parseFloat(t.font) });
        return (...args: any[]) => {
          if (k === "setLineDash") dash = args[0];
          if (k === "clearRect") this.calls = [];
          this.calls.push({ op: k, args, fill: t.fillStyle, stroke: t.strokeStyle, font: t.font, align: t.textAlign, baseline: t.textBaseline, line: t.lineWidth, alpha: t.globalAlpha, dash });
        };
      },
      set: (t, k: string, v) => { t[k] = v; return true; },
    });
  }
}

export function install(css: string): void {
  const vars = new Map([...css.matchAll(/(--[a-z-]+):\s*([^;]+);/g)].map((m) => [m[1], m[2]]));
  El.root = new El("html");
  const g = globalThis as any;
  g.document = { createElement: (t: string) => new El(t), createElementNS: (_: string, t: string) => new El(t), documentElement: El.root };
  g.getComputedStyle = () => ({ getPropertyValue: (k: string) => vars.get(k) ?? "" });
  g.ResizeObserver = class { observe(): void {} };
  g.window = { devicePixelRatio: 1, setInterval: (f: () => void, ms: number) => setInterval(f, ms), clearInterval: (t: any) => clearInterval(t) };
}

// The recorded calls as an SVG document.
export function toSvg(c: El): string {
  const w = c.width, h = c.height, esc = (s: string) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;");
  let path = "", out = "";
  for (const k of c.calls) {
    const a = k.args, paint = (f: string, s: string) => `fill="${f}" stroke="${s}" stroke-width="${k.line}" opacity="${k.alpha}" stroke-dasharray="${k.dash.join(" ")}"`;
    if (k.op === "beginPath") path = "";
    if (k.op === "moveTo") path += `M${a[0]} ${a[1]}`;
    if (k.op === "lineTo") path += `L${a[0]} ${a[1]}`;
    if (k.op === "bezierCurveTo") path += `C${a.join(" ")}`;
    if (k.op === "arc") path += `M${a[0] - a[2]} ${a[1]}a${a[2]} ${a[2]} 0 1 0 ${2 * a[2]} 0a${a[2]} ${a[2]} 0 1 0 ${-2 * a[2]} 0`;
    if (k.op === "stroke") out += `<path d="${path}" ${paint("none", k.stroke)}/>`;
    if (k.op === "fill") out += `<path d="${path}" ${paint(k.fill, "none")}/>`;
    if (k.op === "fillRect") out += `<rect x="${a[0]}" y="${a[1]}" width="${Math.max(0, a[2])}" height="${Math.max(0, a[3])}" ${paint(k.fill, "none")}/>`;
    if (k.op === "strokeRect") out += `<rect x="${a[0]}" y="${a[1]}" width="${Math.max(0, a[2])}" height="${Math.max(0, a[3])}" ${paint("none", k.stroke)}/>`;
    if (k.op === "fillText") {
      const size = parseFloat(k.font.replace(/^[^0-9]*/, "")), dy = k.baseline === "top" ? size * 0.85 : k.baseline === "middle" ? size * 0.35 : 0;
      out += `<text x="${a[1]}" y="${a[2] + dy}" font-size="${size}" font-family="Courier" text-anchor="${k.align === "center" ? "middle" : k.align === "right" ? "end" : "start"}" fill="${k.fill}">${esc(String(a[0]))}</text>`;
    }
  }
  return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${w} ${h}" width="${w}" height="${h}"><rect width="${w}" height="${h}" fill="#f7f0dc"/>${out}</svg>`;
}
