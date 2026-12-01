#include "rank/similarity.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cc {

const char* const kModelNames[8] = {"bm25", "bm25+", "bm25l", "tfidf", "dirichlet", "jm", "inl2", "pl2"};

std::optional<SimConfig> SimConfig::named(const std::string& n) {
  for (int i = 0; i < 8; i++)
    if (n == kModelNames[i]) {
      SimConfig c;
      c.model = Model(i);
      if (c.model == BM25L) c.delta = 0.5;
      return c;
    }
  return std::nullopt;
}

Similarity::Similarity(const SimConfig& c, const TermStats& t, double boost) : c_(c), t_(t), boost_(boost) {
  idf_ = std::log(1 + (t.docs - t.df + 0.5) / (t.df + 0.5));
  if (c.model == SimConfig::TfIdf) idf_ = std::log((t.docs + 1) / (t.df + 1)) + 1;
  if (c.model == SimConfig::InL2) idf_ = std::log2((t.docs + 1) / (t.df + 0.5));
  p_ = (t.cf + 1) / (t.total + 1);
}

double Similarity::score(double tf, double len) const {
  if (tf <= 0) return 0;
  double norm = 1 - c_.b + c_.b * len / t_.avg_len, s = 0;
  switch (c_.model) {
    case SimConfig::BM25: s = idf_ * (tf * (c_.k1 + 1) / (tf + c_.k1 * norm)); break;
    case SimConfig::BM25Plus: s = idf_ * (c_.delta + tf * (c_.k1 + 1) / (tf + c_.k1 * norm)); break;
    case SimConfig::BM25L: {
      double x = tf / norm + c_.delta;
      s = idf_ * ((c_.k1 + 1) * x / (c_.k1 + x));
      break;
    }
    case SimConfig::TfIdf: s = (1 + std::log(tf)) * idf_ * idf_ / std::sqrt(std::max(1.0, len)); break;
    case SimConfig::Dirichlet: s = std::log(1 + tf / (c_.mu * p_)) + std::log(c_.mu / (len + c_.mu)); break;
    case SimConfig::JelinekMercer: s = std::log(1 + (1 - c_.lambda) / c_.lambda * (tf / std::max(1.0, len)) / p_); break;
    case SimConfig::InL2: {
      double tfn = tf * std::log2(1 + c_.c * t_.avg_len / std::max(1.0, len));
      s = idf_ * (tfn / (tfn + 1));
      break;
    }
    case SimConfig::PL2: {
      double tfn = tf * std::log2(1 + c_.c * t_.avg_len / std::max(1.0, len)), l = t_.cf / std::max(1.0, t_.docs);
      s = (tfn * std::log2(tfn / l) + (l + 1 / (12 * tfn) - tfn) * 1.4426950408889634 + 0.5 * std::log2(6.283185307179586 * tfn)) / (tfn + 1);
      break;
    }
  }
  return s > 0 ? boost_ * s : 0;
}

double Similarity::bound(const Impacts& im) const {
  if (!c_.monotone()) return INFINITY;
  double m = 0;
  for (auto& i : im) m = std::max(m, score(i.freq, i.len));
  // Monotone in exact arithmetic only; the slack keeps the bound safe after rounding.
  return m * (1 + 1e-9);
}

std::string Similarity::describe(double tf, double len) const {
  char b[256];
  std::snprintf(b, sizeof b, "%s: freq=%g len=%g avg=%.4g df=%g cf=%g docs=%g idf=%.4g boost=%g", kModelNames[c_.model], tf, len,
                t_.avg_len, t_.df, t_.cf, t_.docs, idf_, boost_);
  return b;
}

}  // namespace cc
