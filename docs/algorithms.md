# Algorithms

## Ranked retrieval

Every evaluation strategy finishes a document in the same routine, adding clause contributions in query order, so
scores are equal bit for bit and results can be compared exactly, ties included.

- **Exhaustive** document-at-a-time, and **term-at-a-time** with one accumulator per document.
- **MaxScore**: lists sorted by their score bound; those whose bounds together cannot pass the threshold are only probed.
- **WAND**: the pivot is the first list at which the running sum of bounds passes the threshold.
- **Block-Max WAND**: before scoring the pivot, bounds of the blocks that would hold it are added; if even they cannot pass,
  everything up to the nearest block end is skipped.
- **Conjunctions** leapfrog from the rarest list, galloping over the skip table, and use the same block bounds.

Safety argument. A list's bound is the maximum of the score over its impact frontier; by monotonicity it is at least the score
of any document in the block. Documents arrive in increasing order, so a later document enters a full heap only with a strictly
greater score; discarding documents whose bound does not exceed the threshold therefore loses nothing. Bounds are sums taken in
a different order from scores, so comparisons allow a relative slack of 1e-9. Divergence-from-randomness PL2 is not monotone;
its bounds are infinite and nothing is skipped. A sloppy phrase counts first-term positions, so its bound uses the first term's
frontier for every term. (An earlier version used each term's own frontier; the oracle found the difference.)

The optimiser only makes rewrites that keep scores bit-identical: unwrapping, dropping empty clauses, flattening a leading
conjunction, removing repeated filters.

## Merging

Segments hold consecutive insertion ranges, and only adjacent segments are merged (four of a size tier at a time), so document
order is insertion order for ever. Deletions are recorded at once but published at the next flush, together with any replacement,
so a snapshot never sees half an update. A merge drops only deletions already published and carries over the rest. Statistics
include deleted documents until a merge drops them.

## Regular expressions

Patterns become a lazily determinised automaton over code points. `grep()` first derives a boolean formula over trigrams that any
matching text must satisfy (in the manner of Russ Cox's code search): exact strings while they stay few, otherwise prefixes,
suffixes and what straddles concatenations. Candidates are verified against the stored text.

## Vectors

HNSW with the pruning heuristic that keeps a neighbour only if it is closer to the base than to any kept neighbour. Segments with
at most 1000 vectors are scanned. IVF-PQ is available as a library: k-means++ lists, residual product quantisation, and per-vector
reconstruction errors, so the triangle inequality bounds every approximate distance and re-ranking can stop with an exact answer
for the probed lists.

## Ranking models

BM25, BM25+, BM25L, a pivotless TF-IDF, Dirichlet and Jelinek-Mercer language models (negative contributions clipped to zero;
query-length terms dropped), InL2 and PL2. Collection probabilities use add-one counts.

## Learning, feedback, diversity, topics

LambdaMART: pairwise lambda gradients weighted by the change in full-list nDCG, exact greedy best-first regression trees, Newton leaf
values. Also a pairwise logistic ranker and coordinate ascent on nDCG. RM3 and Rocchio feedback; reciprocal rank fusion and CombSUM;
MMR and xQuAD; PageRank and HITS; LSI by one-sided Jacobi or randomised SVD; pLSI by EM; LDA by collapsed Gibbs sampling; MinHash with banding,
SimHash and winnowing; the position-based click model fitted by EM, cascade clicks and team-draft interleaving.

## Distribution

Shards and replicas live in one process. A search gathers statistics, expansions, joins and nearest-neighbour cut-offs over all shards, then
each shard ranks with them, on at most four threads. Inside a shard documents are in sequence order, so each shard's top k is the cut a single index
would make. With no pending deletions the merged answer equals the single index exactly. Re-indexing copies a snapshot in sequence order
and replays the write log.
