#!/usr/bin/env python3
"""Independent checks of the command line against Python's standard library.

usage: oracle.py path/to/concordat

Re-implements BM25 ranking, boolean and range matching, facets, nDCG/MAP/MRR/ERR, the paired t and Wilcoxon tests, and
compares Unicode normalisation with unicodedata. Shares no code with the engine.
"""
import datetime
import itertools
import json
import math
import os
import random
import re
import subprocess
import sys
import tempfile
import unicodedata

EXE = os.path.abspath(sys.argv[1])
checks = 0


def run(*args, stdin=None):
    p = subprocess.run([EXE, *args], input=stdin, capture_output=True, text=True, timeout=300)
    if p.returncode != 0:
        raise SystemExit("concordat %s failed: %s" % (args, p.stderr))
    return [json.loads(x) for x in p.stdout.splitlines() if x]


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("FAIL " + what)


def near(a, b, what, tol=1e-9):
    check(abs(a - b) <= tol * (1 + abs(b)), "%s: %r vs %r" % (what, a, b))


def tokens(s):
    return re.findall(r"[a-z0-9]+(?:'[a-z]+)*", s.lower())


def student_p(t, v):
    """Two-sided p by Simpson integration of the density."""
    t = abs(t)
    c = math.exp(math.lgamma((v + 1) / 2) - math.lgamma(v / 2)) / math.sqrt(v * math.pi)
    n = 20000
    h = t / n
    f = lambda x: c * (1 + x * x / v) ** (-(v + 1) / 2)
    s = f(0) + f(t) + sum((4 if i % 2 else 2) * f(i * h) for i in range(1, n))
    return max(0.0, 1 - 2 * s * h / 3)


def wilcoxon_p(a, b):
    d = sorted((x - y for x, y in zip(a, b) if x != y), key=abs)
    n = len(d)
    if n == 0:
        return 1.0
    ranks = {}
    tie = 0
    i = 0
    while i < n:
        j = i
        while j < n and abs(d[j]) == abs(d[i]):
            j += 1
        for k in range(i, j):
            ranks[k] = (i + 1 + j) / 2
        tie += (j - i) ** 3 - (j - i)
        i = j
    plus = sum(ranks[k] for k in range(n) if d[k] > 0)
    total = n * (n + 1) / 2
    w = min(plus, total - plus)
    if n <= 25 and tie == 0:
        ways = {0: 1}
        for r in range(1, n + 1):
            nx = dict(ways)
            for s, c in ways.items():
                nx[s + r] = nx.get(s + r, 0) + c
            ways = nx
        return min(1.0, 2 * sum(c for s, c in ways.items() if s <= w) / 2 ** n)
    sd = math.sqrt(n * (n + 1) * (2 * n + 1) / 24 - tie / 48)
    return min(1.0, math.erfc(-((w - total / 2) / sd) / math.sqrt(2)))


def main():
    rnd = random.Random(5)
    with tempfile.TemporaryDirectory() as tmp:
        ix = os.path.join(tmp, "ix")
        lib = run("generate", "--docs", "800", "--seed", "9", "--dim", "0")
        path = os.path.join(tmp, "lib.jsonl")
        with open(path, "w") as f:
            f.writelines(json.dumps(d) + "\n" for d in lib)
        run("index", ix, path, "--stem", "none", "--flush-every", "150")
        docs = {d["id"]: tokens(d["body"]) for d in lib}
        order = {d["id"]: i for i, d in enumerate(lib)}
        n = len(docs)
        avg = sum(map(len, docs.values())) / n
        df = {}
        for t in docs.values():
            for w in set(t):
                df[w] = df.get(w, 0) + 1
        vocab = sorted(df)

        def bm25(words):
            out = {}
            for d, t in docs.items():
                s, hit = 0.0, False
                for w in words:
                    tf = t.count(w)
                    if not tf:
                        continue
                    hit = True
                    idf = math.log(1 + (n - df[w] + 0.5) / (df[w] + 0.5))
                    s += idf * (tf * 2.2 / (tf + 1.2 * (1 - 0.75 + 0.75 * len(t) / avg)))
                if hit:
                    out[d] = s
            return out

        for q in range(60):
            words = rnd.sample(sorted(vocab, key=lambda w: -df[w])[:200], rnd.randint(1, 4))
            want = sorted(bm25(words).items(), key=lambda x: (-round(x[1], 9), order[x[0]]))
            got = run("search", ix, " ".join("body:" + w for w in words), "--k", "10", "--algo", rnd.choice(["bmw", "wand", "maxscore", "taat"]))
            check(got[-1]["total"] == len(want), "match count")
            for g, (d, s) in zip(got[:-1], want):
                near(g["score"], s, "bm25 score")
                near(bm25(words)[g["id"]], s, "bm25 document")
        for q in range(40):
            a, b, c = rnd.sample(vocab[:400], 3)
            lo, hi = sorted((rnd.randint(1700, 2000), rnd.randint(1700, 2000)))
            got = run("search", ix, "(body:%s OR body:%s) AND year:[%d TO %d} AND NOT body:%s" % (a, b, lo, hi, c), "--k", "1000")
            want = {d["id"] for d in lib if (a in docs[d["id"]] or b in docs[d["id"]]) and lo <= d["year"] < hi and c not in docs[d["id"]]}
            check({g["id"] for g in got[:-1]} == want, "boolean matching")
        top = sorted(vocab, key=lambda w: -df[w])[:30]
        for a, b in itertools.product(top[:8], top[8:16]):
            got = run("search", ix, 'body:"%s %s"' % (a, b), "--k", "1000")
            want = {d for d, t in docs.items() if any(x == (a, b) for x in zip(t, t[1:]))}
            check({g["id"] for g in got[:-1]} == want, "phrase matching")
        agg = run("aggregate", ix, json.dumps({"s": {"terms": {"field": "subject", "size": 50}}, "y": {"histogram": {"field": "year", "interval": 25}},
                                               "t": {"stats": {"field": "pages"}}, "d": {"date_histogram": {"field": "added", "interval": "year"}}}))[0]
        tags, years, added = {}, {}, {}
        for d in lib:
            for s in d["subject"]:
                tags[s] = tags.get(s, 0) + 1
            years[d["year"] // 25 * 25] = years.get(d["year"] // 25 * 25, 0) + 1

            y = str((datetime.date(1970, 1, 1) + datetime.timedelta(days=d["added"] // 86400)).year)
            added[y] = added.get(y, 0) + 1
        check({b["key"]: b["count"] for b in agg["s"]["buckets"]} == tags, "terms facet")
        check({b["key"]: b["count"] for b in agg["y"]["buckets"]} == years, "histogram")
        check({b["key"]: b["count"] for b in agg["d"]["buckets"]} == added, "date histogram")
        pages = [d["pages"] for d in lib]
        near(agg["t"]["mean"], sum(pages) / n, "mean")
        near(agg["t"]["variance"], sum((p - sum(pages) / n) ** 2 for p in pages) / n, "variance")

        # Evaluation, recomputed from the engine's own ranked lists.
        judged = run("generate", "--docs", "800", "--seed", "9", "--dim", "0", "--judgements", "24")
        jp = os.path.join(tmp, "j.jsonl")
        with open(jp, "w") as f:
            f.writelines(json.dumps(j) + "\n" for j in judged)
        table = run("evaluate", ix, jp, "--models", "bm25,tfidf,jm", "--k", "10")
        per = {}
        for row in table:
            nd, ap, rr, er, pr = [], [], [], [], []
            mx = max(max(j["grades"].values()) for j in judged)
            for j in judged:
                g = j["grades"]
                r = [x["id"] for x in run("search", ix, j["query"], "--k", "1000", "--model", row["model"])[:-1]]
                gain = lambda d: 2 ** g.get(d, 0) - 1
                dcg = sum(gain(d) / math.log2(i + 2) for i, d in enumerate(r[:10]))
                best = sum((2 ** x - 1) / math.log2(i + 2) for i, x in enumerate(sorted(g.values(), reverse=True)[:10]))
                nd.append(dcg / best)
                hits, s = 0, 0.0
                for i, d in enumerate(r):
                    if g.get(d, 0) > 0:
                        hits += 1
                        s += hits / (i + 1)
                ap.append(s / sum(x > 0 for x in g.values()))
                rr.append(next((1 / (i + 1) for i, d in enumerate(r) if g.get(d, 0) > 0), 0))
                pr.append(sum(g.get(d, 0) > 0 for d in r[:10]) / 10)
                go, e = 1.0, 0.0
                for i, d in enumerate(r[:10]):
                    stop = gain(d) / 2 ** mx
                    e += go * stop / (i + 1)
                    go *= 1 - stop
                er.append(e)
            per[row["model"]] = nd
            m = lambda v: sum(v) / len(v)
            for k, v in (("ndcg", nd), ("map", ap), ("mrr", rr), ("err", er), ("precision", pr)):
                near(row[k], m(v), "%s of %s" % (k, row["model"]))
            if "p_t" in row:
                d = [x - y for x, y in zip(nd, per["bm25"])]
                mean = m(d)
                sd = math.sqrt(sum((x - mean) ** 2 for x in d) / (len(d) - 1))
                near(row["p_t"], student_p(mean / (sd / math.sqrt(len(d))), len(d) - 1), "t test", 1e-7)
                near(row["p_wilcoxon"], wilcoxon_p(nd, per["bm25"]), "wilcoxon", 1e-7)

        # Normalisation against unicodedata over the documented subset.
        alphabet = [chr(c) for c in itertools.chain(range(0xC0, 0x180), range(0x1E00, 0x1F00), range(0x3B1, 0x3CA), range(0x430, 0x450), range(0x61, 0x7B))
                    if unicodedata.category(chr(c)).startswith("L")]
        marks = [chr(c) for c in range(0x300, 0x330)]
        for i in range(0, 150):
            w = "".join(rnd.choice(alphabet) + (rnd.choice(marks) if rnd.random() < 0.3 else "") + (rnd.choice(marks) if rnd.random() < 0.1 else "")
                        for _ in range(rnd.randint(1, 6)))
            got = run("analyze", w)
            want = unicodedata.normalize("NFC", unicodedata.normalize("NFC", w).casefold())
            check(got[0]["term"] == want, "normalising %r: %r vs %r" % (w, got[0]["term"], want))
    print("%d checks against independent Python passed" % checks)


if __name__ == "__main__":
    main()
