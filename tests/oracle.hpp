// The naive scan oracle: documents are re-analysed from their stored source and every query node is evaluated straight
// from its definition, one document at a time.
#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "query/search.hpp"

struct OracleDoc {
  cc::Json src;
  std::string id;
  bool live = true;
  uint32_t doc = 0;
  std::map<std::string, std::map<std::string, std::vector<uint32_t>>> words;  // field -> term -> positions
  std::map<std::string, uint32_t> len;
  std::map<std::string, std::vector<std::string>> keys;
  std::map<std::string, double> num;
  std::map<std::string, std::pair<double, double>> geo;
  std::map<std::string, std::vector<float>> vec;
  std::map<std::string, std::string> text;
};

class Oracle {
 public:
  Oracle(const cc::Snapshot& s, cc::SimConfig sim);
  std::vector<cc::Hit> all(const cc::QPtr& q);                // live matches by document
  std::vector<cc::Hit> top(const cc::QPtr& q, size_t k);
  std::optional<double> eval(const cc::Query& q, const OracleDoc& d, double boost);
  const std::vector<OracleDoc>& docs() const { return docs_; }

 private:
  cc::TermStats stats(const std::string& f, const std::string& t);
  double term(const std::string& f, const std::string& t, double tf, const OracleDoc& d, double boost);
  std::vector<OracleDoc> docs_;
  cc::SimConfig sim_;
  std::map<std::pair<std::string, std::string>, cc::TermStats> cache_;
  std::map<std::string, std::vector<std::string>> vocab_;
};
