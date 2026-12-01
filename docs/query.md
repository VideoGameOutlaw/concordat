# Query language

| Form | Meaning |
|---|---|
| `word`, `field:word` | Analysed like the field. Without a field, every text field (or `--field`), scores added. |
| `a b`, `a OR b` | Either (with `--and`, juxtaposition means both) |
| `a AND b`, `NOT a`, `+a`, `-a`, `#a` | Both; excluded; required; excluded; required but not scored. `NOT` binds tighter than `AND`, `AND` tighter than `OR`. |
| `(a b)`, `field:(a b)`, `a^2.5` | Grouping; field scope; boost |
| `"a b"`, `"a b"~3` | Phrase; phrase with slop |
| `pre*`, `w?ld*`, `fuzzy~1`, `/regex/` | Terms by pattern. Constant score, except fuzzy, which adds up to 50 terms weighted by closeness. |
| `n:5`, `n:[1 TO 9}`, `n:>=3`, `n:[2001-05 TO *]` | Numeric ranges; `[`/`]` inclusive, `{`/`}` exclusive. Dates (`YYYY-MM`, `YYYY-MM-DD`) are seconds since 1970. |
| `k:[a TO c}` | Term range on a text or keyword field |
| `*`, `field:*`, `_exists_:field` | Everything; documents with the field |
| `near(a, b, n)`, `onear(a, b, n)` | Spans within n gap positions, in any order or in order. Arguments may be spans. |
| `first(span, n)`, `snot(a, b)`, `sor(a, b)` | Span ending by position n; spans of a not overlapping b; union |
| `geo(field, lat, lon, km)`, `box(field, south, west, north, east)` | Distance (haversine) and box |
| `knn(field, [x, ...], k)` | k nearest vectors, score 1 / (1 + squared distance) |
| `sub("text")`, `grep(/regex/)` | Substring or regular expression over the raw text |
| `haschild(q)`, `hasparent(q)` | Joins through the `parent` field; the score is the best related score |
| `const(q, s)`, `log1p(q, field)`, `gauss(q, field, origin, scale)` | Fixed score; score times ln(1 + value); score times a Gaussian |
| `dismax(a, b, tie)`, `atleast(n, a, b, ...)` | Best clause plus tie times the others; at least n clauses |

A backslash escapes any character. Use quotation marks around words containing commas or colons.

## Definitions

- **Phrase with slop s.** A match gives every phrase term a position (different positions for repeated terms) such that the
  differences position - offset all lie within s of each other. The frequency is the number of first-term positions taking
  part in a match. Each term is scored with that frequency.
- **Span score.** Each distinct term of the span query that is present is scored with the number of distinct spans.
- **Fuzzy.** Optimal string alignment distance. Term weight is 1 - d / (1 + longer length).
- **Geography.** Coordinates are quantised to 32 bits per axis (about 5 mm of latitude) before comparison. Boxes do not cross the date line.
- **Ties** go to the document inserted first.
