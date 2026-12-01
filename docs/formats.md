# On-disk formats

All integers are little-endian. `varint` is LEB128 (seven bits per byte). Checksums are CRC-32C. Every reader is
bounds-checked and throws `FormatError`; opening an index verifies every checksum before anything else is read.

## Directory

| File | Contents |
|---|---|
| `commit_G` | The manifest of generation G. The newest readable one wins. |
| `seg_N` | An immutable segment. |
| `del_N` | The deletions of one segment, as a Roaring bitmap. |

A manifest is `CCIDX01\n`, generation, next file number, next sequence number, the configuration (analyser, options,
fields), the list of segments with their checksums and optional deletion files, and a checksum of all of it.

### Commit order

1. Segment files are written when the memtable is flushed and fsynced at commit. Deletion files are written and fsynced.
2. The directory is fsynced, so those names are durable.
3. `commit_G.tmp` is written and fsynced, then renamed to `commit_G`, and the directory is fsynced.
4. Files that the new manifest does not name are removed.

The simulated directory (`src/index/storage.cpp`) can stop at any storage call. It then keeps an arbitrary subset of the
name operations since the last directory fsync and an arbitrary prefix, possibly damaged, of any file that was not
fsynced. Recovery must give exactly the last acknowledged commit, or the one in flight.

## Segment

`CCSEG01\n`, the sections, a footer (name, offset, length and checksum of each section), the footer's checksum and
length, `\nCCEND01`. Sections are named by kind and field number.

| Section | Contents |
|---|---|
| `meta` | Document count and field definitions |
| `terms` | Term dictionary: a transducer from term to offset in `post` |
| `post` | Posting lists |
| `pos` | Positions and byte offsets |
| `len` | Token count per document, bit-packed |
| `key` | Keyword column: sorted dictionary, per-document starts and ordinals, bit-packed |
| `num` | Numeric column: presence bitmap; integers as (value - min) / gcd bit-packed, other numbers as 64-bit sortable patterns |
| `bkd` | Block k-d tree over a numeric or geographic field |
| `gram`, `glist` | Trigram dictionary and partitioned Elias-Fano lists (with `--trigrams`) |
| `fm` | FM-index of the raw text (with `--fm`) |
| `vec` | HNSW graph and vectors |
| `src` | Stored JSON in LZ blocks of 16 documents |
| `seq` | Sequence numbers, bit-packed |

### Posting list

Document frequency, collection frequency, position of its data in `pos`, and the impact frontier of the whole list. Lists of
more than one block (128 documents) then carry fixed-width tables of each block's last document, document offset,
position offset and impact offset, a second skip level holding every eighth block's last document, and the block
impacts. The blocks follow: document gaps minus one, then frequencies minus one, each in whichever of varint, bit packing
or PForDelta is smallest. Positions are varint deltas and are decoded only when a phrase, span or highlight asks.

An *impact frontier* is a list of (frequency, length) pairs, increasing in both, such that every document in the block has
some pair with at least its frequency and at most its length. It bounds any score that grows with frequency and shrinks
with length, so the same index serves every monotone model. More than eight pairs are merged pairwise into
(larger frequency, smaller length), which still dominates.

### Transducer

Nodes are written children first: `varint(arcs * 2 + final)`, the final output if final, then for each arc the label byte, its
output and the distance back to its target. Distances are positive, so corrupt data cannot loop. Outputs are pushed
towards the root; the shared part of two outputs is their minimum.

### Elias-Fano, partitioned Elias-Fano, Roaring

Elias-Fano stores low bits packed and high bits in unary, with the position of every 64th one sampled. The partitioned
variant cuts the list into chunks of 128 and stores each as a run, a bitmap or Elias-Fano. Roaring keeps sorted arrays or bitmaps
in memory per 2^16 values; runs are used on disk.

### Block k-d tree

Each node stores its tight bounding box. Inner nodes split at the median of the wider dimension and store the byte length of the
left subtree; leaves hold up to 64 points, bit-packed against the box's lower corner, with sorted documents.
