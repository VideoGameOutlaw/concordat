# Testing

| Part | Compared with |
|---|---|
| Every query node | A scan that re-analyses the stored JSON and evaluates each definition directly (`tests/oracle.cpp`), over random corpora and random nested queries |
| Top-k algorithms | Each other and the sorted exhaustive list: documents, bits of the score, ties, cursors |
| Codecs, Elias-Fano, Roaring, packed arrays | Plain vectors and sets; random access and search as well as round trips |
| Transducers | `std::map`; the state count equals the number of distinct residual functions, computed separately |
| Levenshtein automata | Dynamic programming, with and without swaps |
| Regular expressions, trigram plans | A backtracking matcher; a plan must accept every matching text |
| Suffix arrays, wavelet matrix, FM-index, k-d tree | Sorting, counting and scanning |
| HNSW, IVF-PQ | Exact neighbours; every error bound is checked |
| Index | `std::map` under random put, delete, flush, merge, commit and reopen |
| Crashes | A crash at every storage operation, four different losses each |
| Corruption | Bit flips and truncation must be refused; with checksums recomputed, they must never crash the reader |
| Concurrency | Readers during merges and updates must see one whole round of writes |
| HyperLogLog, t-digest | Exact counts and ranks, against published errors |
| LambdaMART | Finite differences of the pairwise cost; first splits against every split |
| LDA | Full enumeration of a seven-token corpus |
| Metrics | Hand-computed values; `tools/oracle.py` recomputes metrics, tests, BM25, boolean, phrase and facet results in plain Python |
| Click models | Planted parameters |
| Shards | A single index, bit for bit, with failed and recovered replicas |
| Page engine | The C++ program: stemming, match counts and scores for six models |
| Drawers | Built and driven under node with a recording canvas at three widths; in Chromium in CI |

`tools/mutants.py` plants bugs one at a time and requires a test to fail. `CONCORDAT_SCALE=25` shrinks the randomised tests for sanitizer runs.
Random tests are seeded, so a failure repeats. The concurrency test is the exception.
