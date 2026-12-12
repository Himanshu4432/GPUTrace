#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "gputrace/events.hpp"

namespace gputrace {

using EventCallback = std::function<void(const TraceEvent&)>;

// Linux eBPF ringbuf collector (enabled when built with -DGPUTRACE_ENABLE_EBPF=ON on Linux)
class EbpfCollector {
 public:
  explicit EbpfCollector(uint32_t target_pid = 0) : target_pid_(target_pid) {}
  ~EbpfCollector();

  bool start(EventCallback cb);
  void poll_once(int timeout_ms);
  void stop();
  [[nodiscard]] bool supported() const;

 private:
  uint32_t target_pid_ = 0;
  EventCallback cb_;
  void* impl_ = nullptr;
};

// NVIDIA CUPTI Activity API collector (enabled when built with -DGPUTRACE_ENABLE_CUPTI=ON)
class CuptiCollector {
 public:
  CuptiCollector() = default;
  ~CuptiCollector();

  bool start(EventCallback cb);
  void flush();
  void stop();
  [[nodiscard]] bool supported() const;

 private:
  EventCallback cb_;
  bool running_ = false;
};

// Load serialized trace events from a simple key=value or TSV/NDJSON capture file
std::vector<TraceEvent> load_trace_file(const std::string& path);

// Deterministic workload trace generator for reproducible benchmarking & CI verification
// Scenarios: "mixed", "cpu-starve", "h2d-bound", "io-stall"
std::vector<TraceEvent> generate_demo_trace(const std::string& scenario = "mixed");

} // namespace gputrace
