#pragma once
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

struct UsageError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Positional arguments and --options. `flags` take no value; everything else that starts with -- does.
struct Args {
  std::vector<std::string> pos;
  std::map<std::string, std::string> opt;
  Args(int argc, char** argv, const std::vector<std::string>& flags, const std::vector<std::string>& valued);
  bool has(const std::string& k) const { return opt.count(k) > 0; }
  std::string get(const std::string& k, const std::string& d = "") const;
  long number(const std::string& k, long d, long lo, long hi) const;
  const std::string& at(size_t i, const char* what) const;
  std::vector<std::string> list(const std::string& k) const;
};
