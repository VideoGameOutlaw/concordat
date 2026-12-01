// Opens the built page in Chromium at several widths: no console errors, no sideways overflow, no word broken mid-way,
// every drawer paints, the keyboard works, and everything still works with timers throttled.
import { createServer } from "node:http";
import { readFileSync } from "node:fs";
import { extname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { chromium } from "playwright";

const root = fileURLToPath(new URL("../dist", import.meta.url));
const types = { ".html": "text/html", ".css": "text/css", ".js": "text/javascript" };
const server = createServer((q, r) => {
  const p = q.url.split("?")[0];
  try {
    const f = join(root, p === "/" ? "index.html" : p);
    r.writeHead(200, { "content-type": types[extname(f)] ?? "application/octet-stream" }).end(readFileSync(f));
  } catch {
    r.writeHead(404).end();
  }
}).listen(0);
const url = `http://localhost:${server.address().port}/`;
const browser = await chromium.launch();
let failures = 0;
const check = (ok, what) => { if (!ok) { failures++; console.log("FAIL " + what); } };
const drawers = ["cards", "skipping", "words", "neighbours", "segments", "models"];

for (const width of [320, 375, 768, 1024, 1440]) {
  const page = await browser.newPage({ viewport: { width, height: 800 } });
  page.on("console", (m) => check(m.type() !== "error", `${width}: console ${m.text()}`));
  page.on("pageerror", (e) => check(false, `${width}: ${e}`));
  for (const d of drawers) {
    await page.goto(url + "#" + d);
    await page.reload();
    await page.waitForSelector("main h2");
    const over = await page.evaluate(() => document.documentElement.scrollWidth - document.documentElement.clientWidth);
    check(over <= 0, `${d} at ${width}: page is ${over}px too wide`);
    const inked = await page.evaluate(() => [...document.querySelectorAll("main canvas")].map((c) => {
      const px = c.getContext("2d").getImageData(0, 0, c.width, c.height).data;
      let n = 0;
      for (let i = 3; i < px.length; i += 4) if (px[i]) n++;
      return n;
    }));
    check(inked.every((n) => n > 300), `${d} at ${width}: canvas ink ${inked}`);
    check(d === "cards" || inked.length === 1, `${d}: canvas missing`);
    // A word broken across lines has client rects at more than one height.
    const broken = await page.evaluate(() => {
      const out = [], w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
      while (w.nextNode()) {
        const t = w.currentNode;
        for (const m of t.data.matchAll(/[A-Za-z]{2,}/g)) {
          const r = document.createRange();
          r.setStart(t, m.index);
          r.setEnd(t, m.index + m[0].length);
          if (new Set([...r.getClientRects()].map((x) => Math.round(x.top))).size > 1) out.push(m[0]);
        }
      }
      return out;
    });
    check(broken.length === 0, `${d} at ${width}: broken words ${broken}`);
    if (process.env.SHOTS) await page.screenshot({ path: join(process.env.SHOTS, `${d}-${width}.png`), fullPage: true });
  }
  await page.close();
}

const page = await browser.newPage({ viewport: { width: 375, height: 800 } });
await page.goto(url);
await page.focus("#tab-cards");
await page.keyboard.press("ArrowRight");
check(await page.getAttribute("#tab-skipping", "aria-selected") === "true", "arrow keys move between drawers");
check((await page.textContent("main h2")).startsWith("How most"), "the drawer opened");
// A few frames per second: timers at 250 ms.
const slow = await page.context().newCDPSession(page);
await slow.send("Emulation.setCPUThrottlingRate", { rate: 20 });
await page.fill("main input[type=range]", "0");
await page.click("text=Play");
await page.waitForTimeout(2500);
check(Number(await page.inputValue("main input[type=range]")) > 5, "the replay keeps pace when throttled");
await slow.send("Emulation.setCPUThrottlingRate", { rate: 1 });
await page.goto(url + "#cards");
await page.fill("main input[type=search]", "(storm");
check((await page.textContent(".error")).includes("expected ')'"), "errors are shown");
await page.fill("main input[type=search]", "+subject:bees honey");
check((await page.textContent("main .status")).includes("cards match"), "search runs");
await browser.close();
server.close();
console.log(failures ? `${failures} failures` : "page checks passed");
process.exit(failures ? 1 : 0);
