# Text

The covered subset of Unicode, generated from Python's `unicodedata` by `tools/gen_unicode.py`:

- **Normalisation and case folding**: U+0000-058F (Latin, Greek, Cyrillic, Armenian), U+1E00-1FFF (Latin and Greek
  extended), U+3040-30FF (kana), and Hangul syllables by algorithm. Case folding is full (one letter may become several).
  Compatibility mapping covers only fullwidth ASCII and the Latin ligatures U+FB00-FB06. Canonical mappings outside the subset
  are left alone, for example U+212B ANGSTROM SIGN.
- **Word classes**: the blocks above plus CJK ideographs U+3400-9FFF, Hangul, half- and fullwidth forms. Letters of other scripts
  are treated as separators.

Word segmentation follows the shape of UAX 29, not its full tables: letters and digits join; an apostrophe or middle dot joins
letters; a full stop or comma joins digits; underscore joins both; combining marks and U+200D attach to what precedes them;
each ideograph and hiragana letter is a word; katakana runs join. There is no dictionary segmentation.

The chain is: segment, compatibility map, NFC, fold, NFC, optionally strip accents, drop a final `'s` when stemming, optionally
drop stop words (their positions still count), stem.

- **Stemmers**: Porter (1980), as published and without the later revisions; Harman's S stemmer (1991).
- **Phonetic keys**: American Soundex; NYSIIS without truncation.
- **Language identification**: naive Bayes over character trigrams for English, German, French, Spanish, Italian and Dutch,
  trained on six short paragraphs written for this project. It needs a sentence or so to be reliable.
- **Compounds**: the split with the best geometric mean of part frequencies (Koehn and Knight 2003), with an optional linking `s` or `es`.
- **Spelling**: candidates are dictionary words accepted by a Levenshtein automaton (with neighbour swaps) intersected with the term
  transducer, ranked by log prior minus six times a weighted edit alignment in which neighbouring keys, doubled letters and
  swaps are cheap. The weights are hand-set, not learnt.
