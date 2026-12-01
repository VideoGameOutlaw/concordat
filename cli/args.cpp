#include "args.hpp"

#include <algorithm>
#include <cstdlib>

Args::Args(int argc, char** argv, const std::vector<std::string>& flags, const std::vector<std::string>& valued) {
  bool raw = false;
  for (int i = 2; i < argc; i++) {
    std::string a = argv[i];
    if (!raw && a == "--") { raw = true; continue; }  // everything after "--" is positional (queries may start with --)
    if (raw || a.compare(0, 2, "--")) { pos.push_back(a); continue; }
    std::string k = a.substr(2);
    if (std::find(flags.begin(), flags.end(), k) != flags.end()) { opt[k] = "1"; continue; }
    if (std::find(valued.begin(), valued.end(), k) == valued.end()) throw UsageError("unknown option --" + k);
    if (++i >= argc) throw UsageError("--" + k + " needs a value");
    opt[k] = argv[i];
  }
}

std::string Args::get(const std::string& k, const std::string& d) const {
  auto it = opt.find(k);
  return it == opt.end() ? d : it->second;
}

long Args::number(const std::string& k, long d, long lo, long hi) const {
  auto it = opt.find(k);
  if (it == opt.end()) return d;
  char* end = nullptr;
  long v = std::strtol(it->second.c_str(), &end, 10);
  if (it->second.empty() || *end || v < lo || v > hi) throw UsageError("--" + k + " must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
  return v;
}

const std::string& Args::at(size_t i, const char* what) const {
  if (i >= pos.size()) throw UsageError(std::string("missing ") + what);
  return pos[i];
}

std::vector<std::string> Args::list(const std::string& k) const {
  std::vector<std::string> o;
  std::string s = get(k);
  for (size_t i = 0; i <= s.size() && !s.empty();) {
    size_t e = std::min(s.find(',', i), s.size());
    if (e > i) o.push_back(s.substr(i, e - i));
    i = e + 1;
  }
  return o;
}
