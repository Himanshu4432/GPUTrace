#include "gputrace/correlator.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <unordered_map>

namespace gputrace {

namespace {

struct Interval {
  uint64_t start;
  uint64_t end;
};

std::vector<Interval> merge_intervals(std::vector<Interval> intervals) {
  if (intervals.empty()) return {};
  std::sort(intervals.begin(), intervals.end(),
            [](const Interval& a, const Interval& b) { return a.start < b.start; });
  std::vector<Interval> merged;
  merged.push_back(intervals.front());
  for (size_t i = 1; i < intervals.size(); ++i) {
    if (intervals[i].start <= merged.back().end) {
      merged.back().end = std::max(merged.back().end, intervals[i].end);
    } else {
      merged.push_back(intervals[i]);
    }
  }
  return merged;
}

uint64_t overlap_ns(uint64_t a_start, uint64_t a_end, uint64_t b_start, uint64_t b_end) {
  const uint64_t s = std::max(a_start, b_start);
  const uint64_t e = std::min(a_end, b_end);
  return e > s ? (e - s) : 0;
}

} // namespace

void CorrelationEngine::ingest(const TraceEvent& ev) { events_.push_back(ev); }

void CorrelationEngine::ingest_batch(const std::vector<TraceEvent>& events) {
  events_.insert(events_.end(), events.begin(), events.end());
}

void CorrelationEngine::clear() { events_.clear(); }

CorrelationReport CorrelationEngine::analyze() const {
  CorrelationReport report;
  if (events_.empty()) return report;

  std::vector<TraceEvent> sorted = events_;
  std::sort(sorted.begin(), sorted.end(), [](const TraceEvent& a, const TraceEvent& b) {
    return a.start_ns < b.start_ns;
  });

  uint64_t min_ts = sorted.front().start_ns;
  uint64_t max_ts = min_ts;
  for (const auto& ev : sorted) {
    max_ts = std::max(max_ts, ev.start_ns + ev.duration_ns);
  }
  report.trace_start_ns = min_ts;
  report.trace_end_ns = max_ts;
  report.trace_duration_ns = max_ts > min_ts ? (max_ts - min_ts) : 0;

  LatencyStats cpu_sched, cuda_launch, h2d_copy, disk_io, ttft, itl;

  std::unordered_map<uint64_t, uint64_t> launch_api_ts;
  std::unordered_map<uint64_t, uint64_t> req_queued_ts;
  std::unordered_map<uint64_t, uint64_t> req_last_token_ts;
  std::unordered_map<uint64_t, Interval> req_windows;

  std::vector<Interval> gpu_kernel_intervals;
  std::vector<TraceEvent> sched_events;
  std::vector<TraceEvent> io_events;
  std::vector<TraceEvent> h2d_events;
  std::vector<TraceEvent> alloc_events;
  std::vector<std::pair<uint64_t, uint64_t>> launch_delays; // (exec_start_ns, delay_ns)

  for (const auto& ev : sorted) {
    switch (ev.kind) {
      case EventKind::SchedRunqWait:
        cpu_sched.record_ns(ev.duration_ns);
        sched_events.push_back(ev);
        break;
      case EventKind::BlockIo:
        disk_io.record_ns(ev.duration_ns);
        io_events.push_back(ev);
        break;
      case EventKind::PageAlloc:
        alloc_events.push_back(ev);
        break;
      case EventKind::CudaApiLaunch:
        if (ev.correlation_id != 0) launch_api_ts[ev.correlation_id] = ev.start_ns;
        break;
      case EventKind::CudaKernelExec:
        gpu_kernel_intervals.push_back({ev.start_ns, ev.start_ns + ev.duration_ns});
        if (ev.correlation_id != 0) {
          auto it = launch_api_ts.find(ev.correlation_id);
          if (it != launch_api_ts.end() && ev.start_ns >= it->second) {
            const uint64_t delay = ev.start_ns - it->second;
            cuda_launch.record_ns(delay);
            launch_delays.push_back({ev.start_ns, delay});
          }
        }
        break;
      case EventKind::CudaMemcpyH2D:
        h2d_copy.record_ns(ev.duration_ns);
        h2d_events.push_back(ev);
        break;
      case EventKind::CudaMemcpyD2H:
        break;
      case EventKind::RequestQueued:
        req_queued_ts[ev.request_id] = ev.start_ns;
        req_windows[ev.request_id] = {ev.start_ns, max_ts};
        break;
      case EventKind::FirstToken: {
        auto it = req_queued_ts.find(ev.request_id);
        if (it != req_queued_ts.end() && ev.start_ns >= it->second) {
          ttft.record_ns(ev.start_ns - it->second);
        }
        req_last_token_ts[ev.request_id] = ev.start_ns;
        break;
      }
      case EventKind::DecodeToken: {
        auto it = req_last_token_ts.find(ev.request_id);
        if (it != req_last_token_ts.end() && ev.start_ns >= it->second) {
          itl.record_ns(ev.start_ns - it->second);
        }
        req_last_token_ts[ev.request_id] = ev.start_ns;
        break;
      }
      case EventKind::RequestComplete: {
        auto it = req_windows.find(ev.request_id);
        if (it != req_windows.end()) {
          it->second.end = ev.start_ns;
        }
        break;
      }
      case EventKind::PrefillStart:
        break;
    }
  }

  report.cpu_sched_latency = cpu_sched.summarize();
  report.cuda_launch_latency = cuda_launch.summarize();
  report.h2d_transfer_latency = h2d_copy.summarize();
  report.disk_io_latency = disk_io.summarize();
  report.ttft_latency = ttft.summarize();
  report.inter_token_latency = itl.summarize();

  // Compute active GPU kernel time & locate idle bubbles while requests are pending
  const auto merged_gpu = merge_intervals(gpu_kernel_intervals);
  uint64_t gpu_busy = 0;
  for (const auto& iv : merged_gpu) gpu_busy += (iv.end - iv.start);
  report.gpu_busy_ns = gpu_busy;
  if (report.trace_duration_ns > 0) {
    report.gpu_utilization_pct =
        100.0 * static_cast<double>(gpu_busy) / static_cast<double>(report.trace_duration_ns);
  }

  auto count_pending = [&](uint64_t start, uint64_t end) -> size_t {
    size_t n = 0;
    for (const auto& [req_id, win] : req_windows) {
      if (overlap_ns(start, end, win.start, win.end) > 0) ++n;
    }
    return n;
  };

  std::map<BottleneckCause, std::pair<size_t, uint64_t>> cause_totals;

  for (size_t i = 1; i < merged_gpu.size(); ++i) {
    const uint64_t gap_start = merged_gpu[i - 1].end;
    const uint64_t gap_end = merged_gpu[i].start;
    if (gap_end <= gap_start) continue;
    const uint64_t gap_dur = gap_end - gap_start;
    if (gap_dur < config_.idle_gap_threshold_ns) continue;

    const size_t pending = count_pending(gap_start, gap_end);
    if (pending == 0 && !req_windows.empty()) continue;

    const uint64_t win_start =
        gap_start > config_.overlap_margin_ns ? (gap_start - config_.overlap_margin_ns) : 0;
    const uint64_t win_end = gap_end + config_.overlap_margin_ns;

    uint64_t sched_score = 0;
    uint64_t io_score = 0;
    uint64_t h2d_score = 0;
    uint64_t launch_score = 0;
    size_t alloc_burst = 0;

    for (const auto& ev : sched_events) {
      sched_score += overlap_ns(win_start, win_end, ev.start_ns, ev.start_ns + ev.duration_ns);
    }
    for (const auto& ev : io_events) {
      io_score += overlap_ns(win_start, win_end, ev.start_ns, ev.start_ns + ev.duration_ns);
    }
    for (const auto& ev : h2d_events) {
      h2d_score += overlap_ns(win_start, win_end, ev.start_ns, ev.start_ns + ev.duration_ns);
    }
    for (const auto& [exec_ts, delay] : launch_delays) {
      if (exec_ts >= gap_start && exec_ts <= win_end && delay > 100'000) {
        launch_score = std::max(launch_score, delay);
      }
    }
    for (const auto& ev : alloc_events) {
      if (ev.start_ns >= win_start && ev.start_ns <= win_end) ++alloc_burst;
    }

    IdleBubble bubble;
    bubble.start_ns = gap_start;
    bubble.end_ns = gap_end;
    bubble.duration_ns = gap_dur;
    bubble.pending_requests = pending;

    uint64_t best = 0;
    BottleneckCause cause = BottleneckCause::UnknownHostGap;
    std::ostringstream ev_note;

    if (io_score > best) {
      best = io_score;
      cause = BottleneckCause::DiskIoStall;
    }
    if (h2d_score > best) {
      best = h2d_score;
      cause = BottleneckCause::HostToDeviceTransfer;
    }
    if (sched_score > best) {
      best = sched_score;
      cause = BottleneckCause::CpuSchedStarvation;
    }
    if (best < gap_dur / 5 && launch_score > 150'000) {
      best = launch_score;
      cause = BottleneckCause::CudaLaunchOverhead;
    }
    if (best == 0 && alloc_burst >= 2) {
      cause = BottleneckCause::HostMemoryAlloc;
    }

    bubble.primary_cause = cause;
    ev_note << std::fixed << std::setprecision(1);
    switch (cause) {
      case BottleneckCause::CpuSchedStarvation:
        ev_note << "worker waited " << (sched_score / 1000.0) << " us in Linux runq";
        break;
      case BottleneckCause::HostToDeviceTransfer:
        ev_note << "PCIe H2D copy occupied " << (h2d_score / 1000.0) << " us";
        break;
      case BottleneckCause::DiskIoStall:
        ev_note << "NVMe/block I/O stalled " << (io_score / 1000.0) << " us";
        break;
      case BottleneckCause::CudaLaunchOverhead:
        ev_note << "CUDA kernel launch delayed " << (launch_score / 1000.0) << " us";
        break;
      case BottleneckCause::HostMemoryAlloc:
        ev_note << alloc_burst << " high-order kernel page allocs during gap";
        break;
      case BottleneckCause::UnknownHostGap:
        ev_note << "no overlapping kernel/memcpy stall observed";
        break;
    }
    bubble.evidence = ev_note.str();

    report.idle_bubbles.push_back(bubble);
    report.gpu_idle_while_pending_ns += gap_dur;
    cause_totals[cause].first += 1;
    cause_totals[cause].second += gap_dur;
  }

  for (const auto& [cause, stats] : cause_totals) {
    CauseBreakdown row;
    row.cause = cause;
    row.occurrences = stats.first;
    row.total_idle_ns = stats.second;
    if (report.gpu_idle_while_pending_ns > 0) {
      row.share_percent = 100.0 * static_cast<double>(stats.second) /
                          static_cast<double>(report.gpu_idle_while_pending_ns);
    }
    report.bottlenecks.push_back(row);
  }
  std::sort(report.bottlenecks.begin(), report.bottlenecks.end(),
            [](const CauseBreakdown& a, const CauseBreakdown& b) {
              return a.total_idle_ns > b.total_idle_ns;
            });

  return report;
}

std::string format_report(const CorrelationReport& report) {
  std::ostringstream os;
  os << std::fixed << std::setprecision(2);
  os << "====================================================================\n";
  os << " GPUTrace // Linux + GPU Inference Bottleneck Report\n";
  os << "====================================================================\n";
  os << "Trace Window        : " << (report.trace_duration_ns / 1e6) << " ms\n";
  os << "GPU Active Compute  : " << (report.gpu_busy_ns / 1e6) << " ms ("
     << report.gpu_utilization_pct << "%)\n";
  os << "GPU Idle (Pending)  : " << (report.gpu_idle_while_pending_ns / 1e6) << " ms across "
     << report.idle_bubbles.size() << " bubble(s)\n\n";

  auto print_stat = [&](const char* label, const LatencySummary& s) {
    if (s.count == 0) return;
    os << "  " << std::left << std::setw(24) << label << " n=" << std::setw(5) << s.count
       << "  p50=" << std::setw(8) << s.p50_us << " us"
       << "  p95=" << std::setw(8) << s.p95_us << " us"
       << "  p99=" << std::setw(8) << s.p99_us << " us"
       << "  max=" << s.max_us << " us\n";
  };

  os << "Latency Percentiles:\n";
  print_stat("CPU Sched Runq Wait", report.cpu_sched_latency);
  print_stat("CUDA Launch Latency", report.cuda_launch_latency);
  print_stat("PCIe H2D Memcpy", report.h2d_transfer_latency);
  print_stat("Block / NVMe I/O", report.disk_io_latency);
  print_stat("Time-to-First-Token", report.ttft_latency);
  print_stat("Inter-Token Latency", report.inter_token_latency);

  os << "\nAttributed GPU Idle Root Causes:\n";
  if (report.bottlenecks.empty()) {
    os << "  None (GPU remained saturated without idle bubbles above threshold).\n";
  } else {
    for (const auto& b : report.bottlenecks) {
      os << "  - " << std::left << std::setw(42) << to_string(b.cause)
         << " " << std::setw(6) << b.share_percent << "%  ("
         << (b.total_idle_ns / 1e6) << " ms, " << b.occurrences << " bubbles)\n";
    }
  }
  os << "====================================================================\n";
  return os.str();
}

} // namespace gputrace
