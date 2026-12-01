// Word segmentation and stemming, the same rules as the C++ engine for the scripts the page meets.

export interface Token {
  term: string;
  pos: number;
  begin: number; // UTF-16 offsets
  end: number;
}

const LETTER = /\p{L}/u;
const MARK = /\p{M}/u;
const DIGIT = /\p{Nd}/u;

export function segment(text: string): { begin: number; end: number }[] {
  const ch: { c: string; at: number; k: "L" | "M" | "D" | "" }[] = [];
  let at = 0;
  for (const c of text) {
    ch.push({ c, at, k: LETTER.test(c) ? "L" : MARK.test(c) ? "M" : DIGIT.test(c) ? "D" : "" });
    at += c.length;
  }
  const out: { begin: number; end: number }[] = [];
  const wordy = (j: number): boolean => j < ch.length && (ch[j].k === "L" || ch[j].k === "D");
  for (let i = 0; i < ch.length; ) {
    if (!wordy(i)) { i++; continue; }
    let j = i, last = "";
    const take = (): void => {
      last = ch[j].k;
      j++;
      while (j < ch.length && ch[j].k === "M") j++;
    };
    take();
    while (j < ch.length) {
      const c = ch[j].c;
      if (wordy(j)) take();
      else if (c === "_" && wordy(j + 1)) { j++; take(); }
      else if ((c === "'" || c === "’") && last === "L" && j + 1 < ch.length && ch[j + 1].k === "L") { j++; take(); }
      else if ((c === "." || c === ",") && last === "D" && j + 1 < ch.length && ch[j + 1].k === "D") { j++; take(); }
      else break;
    }
    out.push({ begin: ch[i].at, end: j < ch.length ? ch[j].at : text.length });
    i = j;
  }
  return out;
}

export function normalize(word: string): string {
  let w = word.normalize("NFC").toLowerCase().replaceAll("ß", "ss").normalize("NFC").replaceAll("’", "'");
  if (w.length > 2 && w.endsWith("'s")) w = w.slice(0, -2);
  return w;
}

export function analyze(text: string): Token[] {
  return segment(text).map((s, pos) => ({ term: stem(normalize(text.slice(s.begin, s.end))), pos, begin: s.begin, end: s.end }));
}

// --- Porter's algorithm as published in 1980 ---

function cons(w: string, i: number): boolean {
  const c = w[i];
  if ("aeiou".includes(c)) return false;
  return c !== "y" || i === 0 || !cons(w, i - 1);
}
function measure(w: string): number {
  let m = 0;
  for (let i = 1; i < w.length; i++) if (cons(w, i) && !cons(w, i - 1)) m++;
  return m;
}
function vowel(w: string): boolean {
  for (let i = 0; i < w.length; i++) if (!cons(w, i)) return true;
  return false;
}
const twin = (w: string): boolean => w.length > 1 && w[w.length - 1] === w[w.length - 2] && cons(w, w.length - 1);
function cvc(w: string): boolean {
  const n = w.length;
  return n >= 3 && cons(w, n - 1) && !cons(w, n - 2) && cons(w, n - 3) && !"wxy".includes(w[n - 1]);
}
const STEP2 = "ational:ate tional:tion enci:ence anci:ance izer:ize abli:able alli:al entli:ent eli:e ousli:ous ization:ize ation:ate ator:ate alism:al iveness:ive fulness:ful ousness:ous aliti:al iviti:ive biliti:ble";
const STEP3 = "icate:ic ative: alize:al iciti:ic ical:ic ful: ness:";
const STEP4 = "al ance ence er ic able ible ant ement ment ent ion ou ism ate iti ous ive ize".split(" ");
const rules = (s: string): [string, string][] => s.split(" ").map((r) => r.split(":") as [string, string]);
const TABLE2 = rules(STEP2), TABLE3 = rules(STEP3);

function table(w: string, t: [string, string][]): string {
  for (const [s, r] of t)
    if (w.endsWith(s)) {
      const base = w.slice(0, w.length - s.length);
      return measure(base) > 0 ? base + r : w;
    }
  return w;
}

export function stem(word: string): string {
  if (word.length < 3 || !/^[a-z]+$/.test(word)) return word;
  let w = word;
  if (w.endsWith("sses")) w = w.slice(0, -2);
  else if (w.endsWith("ies")) w = w.slice(0, -2);
  else if (w.endsWith("s") && !w.endsWith("ss")) w = w.slice(0, -1);
  let tail = false;
  if (w.endsWith("eed")) {
    if (measure(w.slice(0, -3)) > 0) w = w.slice(0, -1);
  } else if (w.endsWith("ed") && vowel(w.slice(0, -2))) { w = w.slice(0, -2); tail = true; }
  else if (w.endsWith("ing") && vowel(w.slice(0, -3))) { w = w.slice(0, -3); tail = true; }
  if (tail) {
    if (w.endsWith("at") || w.endsWith("bl") || w.endsWith("iz")) w += "e";
    else if (twin(w) && !"lsz".includes(w[w.length - 1])) w = w.slice(0, -1);
    else if (measure(w) === 1 && cvc(w)) w += "e";
  }
  if (w.endsWith("y") && vowel(w.slice(0, -1))) w = w.slice(0, -1) + "i";
  w = table(table(w, TABLE2), TABLE3);
  for (const s of STEP4)
    if (w.endsWith(s)) {
      const base = w.slice(0, w.length - s.length);
      if ((s !== "ion" || /[st]$/.test(base)) && measure(base) > 1) w = base;
      break;
    }
  if (w.endsWith("e")) {
    const base = w.slice(0, -1), m = measure(base);
    if (m > 1 || (m === 1 && !cvc(base))) w = base;
  }
  if (measure(w) > 1 && twin(w) && w.endsWith("l")) w = w.slice(0, -1);
  return w;
}
