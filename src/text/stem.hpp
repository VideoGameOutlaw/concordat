// Suffix strippers over lower-case ASCII (anything else is returned unchanged), and phonetic keys.
#pragma once
#include <string>
#include <string_view>

namespace cc {

std::string porter_stem(std::string_view w);   // Porter 1980, as published (no later departures)
std::string s_stem(std::string_view w);        // Harman 1991 "S" stemmer
std::string soundex(std::string_view w);       // American Soundex
std::string nysiis(std::string_view w);        // NYSIIS, untruncated

}  // namespace cc
