#!/usr/bin/env python3
"""Black-box tests of the command line on small hand-made documents.  usage: cli_test.py path/to/concordat"""
import json
import os
import subprocess
import sys
import tempfile

EXE = os.path.abspath(sys.argv[1])
checks = 0


def call(*args, stdin=""):
    return subprocess.run([EXE, *args], input=stdin, capture_output=True, text=True, timeout=120)


def out(*args, stdin=""):
    p = call(*args, stdin=stdin)
    assert p.returncode == 0, (args, p.stderr)
    return [json.loads(x) for x in p.stdout.splitlines()]


def eq(a, b):
    global checks
    checks += 1
    assert a == b, (a, b)


def ids(ix, *q):
    return [r["id"] for r in out("search", ix, *q)[:-1]]


def main():
    with tempfile.TemporaryDirectory() as tmp:
        ix = os.path.join(tmp, "ix")
        docs = [
            {"id": "1", "title": "Tide tables", "body": "The tide turns at the harbour. The harbour master keeps tables.", "tags": ["sea", "reference"], "year": 1901, "at": {"lat": 50.1, "lon": -5.5}},
            {"id": "2", "title": "Café stories", "body": "Naïve tales from a café by the harbour.", "tags": ["fiction"], "year": 1955, "at": {"lat": 48.8, "lon": 2.3}},
            {"id": "3", "title": "Clock repair", "body": "How to mend a tower clock and its bell.", "tags": ["craft", "reference"], "year": 1880, "v": [1, 0, 0]},
            {"id": "4", "title": "Bell ringing", "body": "The bell in the tower tells the hour.", "tags": ["craft"], "year": 1930, "v": [0, 1, 0]},
            {"id": "5", "parent": "1", "note": "torn page", "stars": 2},
            {"id": "6", "parent": "3", "note": "excellent diagrams", "stars": 5},
        ]
        lines = "\n".join(json.dumps(d, ensure_ascii=False) for d in docs) + "\n\n"
        eq(out("index", ix, "--trigrams", "--keyword", "shelf", stdin=lines)[0]["documents"], 6)
        eq(ids(ix, "harbour"), ["1", "2"])
        eq(ids(ix, "body:\"tower clock\""), ["3"])
        eq(ids(ix, "body:\"clock tower\""), [])
        eq(sorted(ids(ix, "body:\"clock tower\"~2")), ["3"])
        eq(ids(ix, "tags:reference AND year:[1890 TO *]"), ["1"])
        eq(ids(ix, "café"), ["2"])  # decomposed input, composed index
        eq(sorted(ids(ix, "harbuor~1")), ["1", "2"])
        eq(sorted(ids(ix, "tow*")), ["3", "4"])
        eq(sorted(ids(ix, "grep(/h[a-z]+r\\./)")), ["1", "2", "4"])
        eq(ids(ix, "sub(\"mend a tow\")"), ["3"])
        eq(ids(ix, "geo(at, 50, -5, 100)"), ["1"])
        eq(ids(ix, "knn(v, [0.1, 0.9, 0], 1)"), ["4"])
        eq(ids(ix, "haschild(stars:>=4)"), ["3"])
        eq(sorted(ids(ix, "hasparent(tags:reference)")), ["5", "6"])
        eq(ids(ix, "--", "-harbour +body:the"), ["4"])
        eq(ids(ix, "onear(tower, clock, 0)", "--field", "body"), ["3"])
        eq(ids(ix, "*", "--sort", "year:desc", "--k", "3"), ["2", "4", "1"])
        eq(len(ids(ix, "tags:*", "--collapse", "tags")), 3)
        r = out("search", ix, "harbour", "--k", "1")
        eq(ids(ix, "harbour", "--after", "%r,%d" % (r[0]["score"], r[0]["doc"])), ["2"])
        eq(out("search", ix, "harbour", "--highlight", "body", "--k", "1")[0]["snippet"].count("<b>harbour</b>"), 2)
        eq(out("search", ix, "bell", "--fuse", "bm25,inl2,tfidf")[0]["id"], "4")
        agg = out("aggregate", ix, '{"t":{"terms":{"field":"tags"}}}', "--query", "bell")[0]["t"]["buckets"]
        eq([(b["key"], b["count"]) for b in agg], [("craft", 2), ("reference", 1)])
        ex = out("explain", ix, "bell", "4")[0]
        eq(ex["match"], True)
        eq(abs(ex["score"] - out("search", ix, "bell")[0]["score"]) < 1e-12, True)
        eq(out("suggest", ix, "body", "har")[0]["text"], "harbour")
        eq(out("suggest", ix, "body", "clok", "--correct")[0]["text"], "clock")
        eq(out("similar", ix, "3", "body", "--k", "1")[-1]["query"] != "", True)
        stored = os.path.join(tmp, "q.jsonl")
        with open(stored, "w") as f:
            f.write('{"name":"bells","query":"bell"}\n{"name":"old","query":"year:<1900"}\n{"name":"never","query":"zzz AND bell"}\n')
        eq(out("percolate", ix, stored, stdin='{"id":"n","body":"a bell rang","year":1850}\n')[0]["matches"], ["bells", "old"])
        # Updates, deletion, merging.
        eq(out("index", ix, stdin='{"id":"4","title":"Bell founding","body":"casting in bronze"}\n')[0]["documents"], 6)
        eq(ids(ix, "ringing"), [])
        eq(ids(ix, "bronze"), ["4"])
        eq(out("delete", ix, "2", "nope")[0]["deleted"], 1)
        before = [(h["id"],) for h in out("search", ix, "harbour OR clock OR bronze")[:-1]]
        eq(out("merge", ix)[0]["segments"], 1)
        eq([(h["id"],) for h in out("search", ix, "harbour OR clock OR bronze")[:-1]], before)
        eq(out("check", ix)[0], {"ok": True, "problems": []})
        # Errors: status 2, a message, and nothing changed.
        for args, text in ((["search", ix, "a AND"], "AND needs a clause"), (["search", ix, "year:[1 TO"], "range bound"), (["search", ix, "x", "--model", "magic"], "unknown model"),
                           (["search", ix, "x", "--wat"], "unknown option"), (["search", ix], "missing query"), (["search", os.path.join(tmp, "no"), "x"], "no index"),
                           (["frobnicate"], "unknown command"), (["explain", ix, "x", "zzz"], "no document"), (["plan", "(a"], "expected")):
            p = call(*args)
            eq(p.returncode, 2)
            eq(text in p.stderr, True)
        p = call("index", ix, stdin='{"id":"7","body":"fine"}\n{"id":"8","year":"late"}\n')
        eq(p.returncode, 2)
        eq("line 2" in p.stderr and "year" in p.stderr, True)
        eq(ids(ix, "fine"), [])
        # Damage is found, not crashed on.
        for name in sorted(os.listdir(ix)):
            path = os.path.join(ix, name)
            data = open(path, "rb").read()
            for at in range(0, len(data), max(1, len(data) // 15)):
                with open(path, "wb") as f:
                    f.write(data[:at] + bytes([data[at] ^ 0x55]) + data[at + 1:])
                p = call("check", ix)
                eq(p.returncode, 1)
                eq(json.loads(p.stdout)["ok"], False)
            with open(path, "wb") as f:
                f.write(data)
        eq(call("check", ix).returncode, 0)
        eq(call("search", ix, "\udcff".encode("utf-8", "surrogateescape").decode("latin-1")).returncode, 0)
    print("%d command-line checks passed" % checks)


if __name__ == "__main__":
    main()
