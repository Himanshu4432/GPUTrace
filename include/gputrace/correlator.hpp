#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "gputrace/events.hpp"
#include "gputrace/histogram.hpp"

namespace gputrace {

struct CorrelatorConfig {
  uint64_t idle_gap_threshold_ns = 200'000; // 200 us minimum GPU idle bubble to diagnose
  uint64_t overlap_margin_ns = 150'000;     // 150 us causality lookback window
};

struct IdleBubble {
  uint64_t start_ns = 0;
  uint64_t end_ns = 0;
  uint64_t duration_ns = 0;
  size_t pending_requests = 0;
  BottleneckCause primary_cause = BottleneckCause::UnknownHostGap;
  std::string evidence;
};

struct CauseBreakdown {
  BottleneckCause cause = BottleneckCause::UnknownHostGap;
  size_t occurrences = 0;
  uint64_t total_idle_ns = 0;
  double share_percent = 0.0;
};

struct CorrelationReport {
  uint64_t trace_start_ns = 0;
  uint64_t trace_end_ns = 0;
  uint64_t trace_duration_ns = 0;
  uint64_t gpu_busy_ns = 0;
  uint64_t gpu_idle_while_pending_ns = 0;
  double gpu_utilization_pct = 0.0;

  LatencySummary cpu_sched_latency;
  LatencySummary cuda_launch_latency;
  LatencySummary h2d_transfer_latency;
  LatencySummary disk_io_latency;
  LatencySummary ttft_latency;
  LatencySummary inter_token_latency;

  std::vector<IdleBubble> idle_bubbles;
  std::vector<CauseBreakdown> bottlenecks;
};

class CorrelationEngine {
 public:
  explicit CorrelationEngine(CorrelatorConfig config = {}) : config_(config) {}

  void ingest(const TraceEvent& ev);
  void ingest_batch(const std::vector<TraceEvent>& events);
  void clear();

  [[nodiscard]] const std::vector<TraceEvent>& events() const { return events_; }
  [[nodiscard]] CorrelationReport analyze() const;

 private:
  CorrelatorConfig config_;
  std::vector<TraceEvent> events_;
};

std::string format_report(const CorrelationReport& report);

} // namespace gputrace
