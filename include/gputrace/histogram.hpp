#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace gputrace {

struct LatencySummary {
  size_t count = 0;
  double mean_us = 0.0;
  double p50_us = 0.0;
  double p95_us = 0.0;
  double p99_us = 0.0;
  double max_us = 0.0;
};

class LatencyStats {
 public:
  void record_ns(uint64_t ns) { samples_ns_.push_back(ns); }

  [[nodiscard]] size_t size() const { return samples_ns_.size(); }

  [[nodiscard]] LatencySummary summarize() const {
    LatencySummary out;
    out.count = samples_ns_.size();
    if (samples_ns_.empty()) return out;

    std::vector<uint64_t> sorted = samples_ns_;
    std::sort(sorted.begin(), sorted.end());

    const double sum = std::accumulate(sorted.begin(), sorted.end(), 0.0);
    out.mean_us = (sum / static_cast<double>(sorted.size())) / 1000.0;
    out.p50_us = percentile_ns(sorted, 0.50) / 1000.0;
    out.p95_us = percentile_ns(sorted, 0.95) / 1000.0;
    out.p99_us = percentile_ns(sorted, 0.99) / 1000.0;
    out.max_us = static_cast<double>(sorted.back()) / 1000.0;
    return out;
  }

 private:
  static double percentile_ns(const std::vector<uint64_t>& sorted, double p) {
    if (sorted.size() == 1) return static_cast<double>(sorted[0]);
    const double idx = p * static_cast<double>(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = static_cast<size_t>(std::ceil(idx));
    const double frac = idx - static_cast<double>(lo);
    return static_cast<double>(sorted[lo]) * (1.0 - frac) +
           static_cast<double>(sorted[hi]) * frac;
  }

  std::vector<uint64_t> samples_ns_;
};

} // namespace gputrace
