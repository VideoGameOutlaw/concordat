# Concordat

Concordat is an information-retrieval engine in dependency-free C++20, from Unicode text to learning to rank, with a browser card catalogue that shows its inner workings on a library made up on the spot.

**[Open the live demo](https://videogameoutlaw.github.io/concordat/)**

![The catalogue page: a cabinet of drawers, a query, ranked index cards with highlighted words, and a panel adding up one card's score](docs/page.png)

> Built by Claude Opus 5.5, published as an experiment.

The picture was drawn by the page's own view code. All documents, names and places in it are generated; no outside text is used anywhere.

## What is in it

- **Text**: strict UTF-8, NFC/NFD and full case folding over a documented subset of Unicode, word segmentation, Porter and S stemmers, stop words, n-grams, Soundex and NYSIIS, language identification, synonyms, compound splitting, spelling correction.
- **Index**: positions and offsets, immutable segments with size-tiered merging, crash-safe checksummed commits, updates and deletes, columns, LZ-compressed sources, a minimal transducer as term dictionary, skip tables with per-block impact frontiers. Codecs: varint, bit packing, PForDelta, Elias-Fano, partitioned Elias-Fano, Roaring. Also an FM-index on a wavelet matrix, a trigram index, block k-d trees, HNSW, and IVF-PQ as a library.
- **Queries**: boolean, phrases with slop, prefixes, wildcards, fuzzy terms, regular expressions, ranges, spans, geography, nearest vectors, substring and grep, joins, function scores, boosts; errors that point at the character. Exhaustive, term-at-a-time, MaxScore, WAND and Block-Max WAND evaluation, all returning the same bits. Cursors, sorting, collapsing, highlighting, snippets, more-like-this, completion, percolation, nested aggregations with HyperLogLog and t-digest.
- **Ranking**: BM25, BM25+, BM25L, TF-IDF, Dirichlet, Jelinek-Mercer, InL2, PL2; PageRank and HITS; LambdaMART, pairwise and coordinate-ascent learning; rank fusion, RM3, Rocchio, MMR, xQuAD; nDCG, MAP, ERR and others with three significance tests; click models and interleaving; LSI, pLSI, LDA; MinHash, SimHash, winnowing.
- **Distribution inside one process**: shards, replicas, scatter-gather with global statistics, consistent views, incremental re-indexing.
- **A command line** over JSON lines, for your own documents.
- **A browser catalogue** in strict TypeScript with its own small engine, tested against the C++ one: search with explained scores and facets, Block-Max WAND skipping posting blocks, a Levenshtein automaton walked with a transducer, an HNSW search, segments merging, and six ranking models side by side.

## How it works

A posting list is cut into blocks of 128 documents. Each block carries a short list of (frequency, length) pairs such that every document in it is dominated by one of them. Any scoring model that rises with frequency and falls with length can turn those pairs into an upper bound, so one index serves all such models. Block-Max WAND adds up the bounds of the blocks that could hold the next candidate; if the total cannot beat the worst score in the current top k, everything up to the nearest block end is skipped unread. The result is provably, and by test exactly, what scoring everything would give.

Segments never change. Writes gather in memory, become a segment at a flush, and neighbours of similar size are merged. Only neighbours: document order therefore stays insertion order for ever, ties never move, and a sharded search can cut each shard's list at k and still merge to exactly the single index's answer. A commit writes data, syncs it, syncs the directory, and renames a manifest into place.

Wildcards, regular expressions and misspellings are automata over code points, determinised as they are walked together with the term dictionary. A regular expression over raw text is first turned into a boolean formula over trigrams, which narrows the documents that have to be read.

More in [docs/algorithms.md](docs/algorithms.md), [docs/formats.md](docs/formats.md), [docs/query.md](docs/query.md), [docs/text.md](docs/text.md) and [docs/testing.md](docs/testing.md).

## Build and use

```sh
./build.sh                     # or: cmake -S . -B build && cmake --build build -j 4
build/concordat generate --docs 3000 --notes > library.jsonl
build/concordat index library.idx library.jsonl --trigrams
build/concordat search library.idx 'storm AND "tide gauge"~4' --highlight body
build/concordat search library.idx 'harbuor~1 AND year:[1800 TO 1850]' --sort year:desc
build/concordat search library.idx 'bell tower' --hybrid 'haschild(stars:5) AND bell'
build/concordat explain library.idx 'tide moon' b000694
build/concordat aggregate library.idx '{"by":{"terms":{"field":"subject"},"aggs":{"y":{"percentiles":{"field":"year"}}}}}'
build/concordat suggest library.idx body harbuor --correct
build/concordat generate --docs 3000 --notes --judgements 40 > judged.jsonl
build/concordat evaluate library.idx judged.jsonl --learn
build/concordat help
```

A document is one JSON object per line with a string `id`. Strings are text, arrays of strings are keywords, numbers are numeric columns, `{"lat":..,"lon":..}` is a place, an array of numbers is a vector, and `parent` names a parent document. Field types are fixed by first use.

## Test

```sh
build/concordat_tests                          # CONCORDAT_SCALE=25 for a quarter of the random work
python3 tools/cli_test.py build/concordat      # black-box
python3 tools/oracle.py build/concordat        # against independent Python
python3 tools/mutants.py build                 # planted bugs (after build.sh)
build/concordat_bench 50000
cd web && npm ci && npm run build && CONCORDAT=../build/concordat npm test && npm run e2e
```

## Measured

On a 2013 Xeon E5-1680 v2 at 3 GHz (macOS 15, Apple clang 17, `-O2`), one thread, with other work running, by `concordat_bench 50000`. The index holds no vectors, trigrams or FM-index.

| 50000 documents, 28.6 MB of JSON | |
|---|---|
| index and commit, one thread | 8862 documents/s, 5.1 MB/s |
| merge of 10 segments into one | 4.94 s |
| index size | 32.6 MB (1.14 of the JSON) |
| stored documents | 15.8 MB, 0.55 of the JSON |

| document lists with df >= 128 (1685199 postings) | bits per posting |
|---|---|
| set bound, log2 C(N, df) | 3.19 |
| order-0 entropy of all gaps | 3.81 |
| varint | 8.11 |
| bit packing (128) | 4.72 |
| PForDelta (128) | 4.20 |
| Elias-Fano | 4.57 |
| partitioned Elias-Fano | 4.64 |
| Roaring | 7.33 |
| blocks stored as varint / packed / PFor | 14 / 2338 / 10975 |

| top 10, microseconds (p50 / p95 / p99), documents scored | exhaustive | taat | maxscore | wand | bmw |
|---|---|---|---|---|---|
| 2 common words | 1720 / 2977 / 3443, 29450 | 1598 / 2511 / 2955, 29450 | 664 / 1572 / 2046, 1959 | 889 / 2356 / 3194, 6917 | 1147 / 2915 / 3507, 5449 |
| 5 mixed words | 2577 / 3806 / 4082, 37424 | 2088 / 3058 / 3385, 37424 | 287 / 732 / 1015, 577 | 398 / 922 / 2051, 2068 | 527 / 1200 / 1549, 1617 |
| conjunction of 2 | 316 / 1399 / 2653, 2511 | 314 / 1344 / 2635, 2511 | 401 / 1393 / 2172, 2024 | 395 / 1340 / 2242, 2024 | 393 / 1327 / 2188, 2024 |
| phrase of 2 | 1753 / 4884 / 7810, 341 | 1768 / 4894 / 7883, 341 | 1858 / 5181 / 8300, 340 | 1859 / 5101 / 8376, 340 | 1852 / 5202 / 8331, 340 |

The set bound is what any code for arbitrary sets of those sizes must average. The generated text is close to memoryless, so gap order carries little that a cleverer codec could use; real collections cluster more.

The full test run makes 1.2 million checks in about 65 seconds on four threads: 208,000 random nested queries against the scan oracle (88% with matches), 2,800 top-k queries under five algorithms, 2,708 simulated crashes, 3,600 damaged segments. All 26 planted bugs are caught. Address and undefined-behaviour sanitizer runs (at a reduced scale) and thread-sanitizer runs of the threaded tests are clean. The random query test found one real bug late: the bound for sloppy phrases was too low (see docs/algorithms.md).

HNSW on 4,000 clustered 16-dimensional vectors found every one of the true ten nearest in 100 queries, at 289 distance computations each. That data is easy; expect less elsewhere. HyperLogLog with 4,096 registers had an RMS error of 1.1% (published standard error 1.6%).

## Limitations

- Built to be read and tested, not to compete with production engines. Segments are read whole into memory, indexing is single-threaded, and there is no network layer: shards and replicas live in one process.
- Unicode covers Latin, Greek, Cyrillic, Armenian, Hangul, kana and ideographs, with a simplified UAX 29. Other scripts are treated as separators.
- Only BM25 and its relatives, the language models and InL2 can skip. PL2 is not monotone and is always evaluated in full.
- Statistics count deleted documents until a merge drops them, so scores shift slightly at merges, and sharded scores match a single index exactly only when no deletions are pending.
- Block-Max WAND is not the fastest choice on an index this small: checking bounds costs more than it saves, and plain MaxScore wins. The numbers above say so.
- Phrase queries decode the positions of whole blocks and are slow on common words. Spans and joins evaluate their candidates eagerly. Unordered spans take at most five clauses.
- Fuzzy queries use at most the 50 closest terms. Prefixes, wildcards and regular expressions score a constant.
- HNSW is approximate on segments above 1000 vectors and is rebuilt at every merge. IVF-PQ, LSI, pLSI, PageRank, HITS, MMR, xQuAD, Rocchio and the click models are library code without a command.
- The concurrency test exercises real threads and is not exhaustive. Crash safety is tested against a simulated disk, not by cutting power.
- Language identification knows six languages from one paragraph each; spelling weights are hand-set.
- Judgements for `evaluate` are synthetic, derived from subject labels and word overlap. They exercise the tooling and say nothing about real relevance.

## Licence

MIT
