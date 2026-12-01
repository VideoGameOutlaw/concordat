// UTF-8, normalisation (NFD/NFC plus a small compatibility set), case folding and word segmentation over the
// documented subset of Unicode (docs/text.md). Code points outside the subset pass through unchanged.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cc {

using Cps = std::u32string;

// Strict: rejects overlong forms, surrogates and anything above U+10FFFF. Returns npos or the first bad byte.
size_t utf8_error(std::string_view s);
// Decodes one code point at i and advances; malformed input yields U+FFFD and advances one byte.
char32_t utf8_next(std::string_view s, size_t& i);
void utf8_put(std::string& o, char32_t c);
Cps utf8_decode(std::string_view s);
std::string utf8_encode(const Cps& c);

Cps nfd(const Cps& s);
Cps nfc(const Cps& s);
Cps compat(const Cps& s);      // fullwidth ASCII and Latin ligatures to their plain forms
Cps case_fold(const Cps& s);   // full folding, so one code point may become several
Cps strip_marks(const Cps& s); // drops combining marks after NFD

enum class Cls : uint8_t { Other, Letter, Mark, Digit, Ideo, Hira, Kata };
Cls classify(char32_t c);

struct Word {
  size_t begin, end;  // byte offsets
  bool numeric;
};
// Letters and digits join; ' and similar join letters; . and , join digits; _ joins both; ideographs and hiragana
// stand alone; katakana runs join; marks and U+200D attach to what precedes them.
std::vector<Word> segment_words(std::string_view s);

}  // namespace cc
