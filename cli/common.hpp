// Helpers shared by the commands.
#pragma once
#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>

#include "args.hpp"
#include "index/index.hpp"
#include "query/ast.hpp"
#include "rank/eval.hpp"

inline std::istream& open_input(const std::string& name, std::ifstream& f) {
  if (name == "-") return std::cin;
  f.open(name, std::ios::binary);
  if (!f) throw UsageError("cannot open " + name);
  return f;
}

template <class F>
size_t each_line(const std::string& name, F f) {
  std::ifstream file;
  std::istream& in = open_input(name, file);
  std::string line;
  size_t n = 0, done = 0;
  while (std::getline(in, line)) {
    n++;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.find_first_not_of(" \t") == std::string::npos) continue;
    try {
      f(line);
    } catch (const std::exception& e) {
      throw cc::IndexError(name + " line " + std::to_string(n) + ": " + e.what());
    }
    done++;
  }
  return done;
}

inline std::shared_ptr<cc::Directory> existing(const std::string& p) { return std::make_shared<cc::FsDirectory>(p, false); }

inline cc::SnapshotPtr open_snapshot(const std::string& p) {
  auto dir = existing(p);
  auto names = dir->list();
  if (std::none_of(names.begin(), names.end(), [](auto& n) { return n.rfind("commit_", 0) == 0; })) throw cc::IndexError("no index at " + p);
  cc::Index ix(dir);
  return ix.snapshot();
}


struct Judged {
  std::string text;
  cc::Grades grades;
};
std::vector<Judged> read_judged(const std::string& file, int& max_grade);

int cmd_topics(int argc, char** argv);
// Two-fold cross-validated LambdaMART over the scores of every model: one ranked list per query, in order.
std::vector<cc::Run> learned_runs(const cc::SnapshotPtr& snap, const std::vector<Judged>& js, const cc::ParseOptions& po);
