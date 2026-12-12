#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

#include "gputrace/collectors.hpp"
#include "gputrace/correlator.hpp"
#include "gputrace/histogram.hpp"
#include "gputrace/perfetto_exporter.hpp"

namespace {

void test_latency_percentiles() {
  gputrace::LatencyStats stats;
  for (uint64_t i = 1; i <= 100; ++i) {
    stats.record_ns(i * 10'000ULL); // 10 us .. 1000 us
  }
  const auto s = stats.summarize();
  assert(s.count == 100);
  assert(std::abs(s.p50_us - 505.0) < 1.0);
  assert(std::abs(s.p95_us - 950.5) < 1.0);
  assert(std::abs(s.p99_us - 990.1) < 1.0);
  assert(std::abs(s.max_us - 1000.0) < 0.01);
}

void test_cpu_starvation_attribution() {
  gputrace::CorrelationEngine engine;
  engine.ingest_batch(gputrace::generate_demo_trace("cpu-starve"));
  const auto report = engine.analyze();

  assert(report.gpu_busy_ns > 0);
  assert(!report.idle_bubbles.empty());
  assert(!report.bottlenecks.empty());
  assert(report.bottlenecks.front().cause == gputrace::BottleneckCause::CpuSchedStarvation);
  assert(report.bottlenecks.front().share_percent > 90.0);
  assert(report.cpu_sched_latency.count > 0);
  assert(report.ttft_latency.count == 2);
  assert(report.inter_token_latency.count > 0);
}

void test_h2d_and_io_attribution() {
  {
    gputrace::CorrelationEngine engine;
    engine.ingest_batch(gputrace::generate_demo_trace("h2d-bound"));
    const auto report = engine.analyze();
    assert(!report.bottlenecks.empty());
    assert(report.bottlenecks.front().cause == gputrace::BottleneckCause::HostToDeviceTransfer);
  }
  {
    gputrace::CorrelationEngine engine;
    engine.ingest_batch(gputrace::generate_demo_trace("io-stall"));
    const auto report = engine.analyze();
    assert(!report.bottlenecks.empty());
    assert(report.bottlenecks.front().cause == gputrace::BottleneckCause::DiskIoStall);
  }
}

void test_mixed_and_perfetto_export() {
  gputrace::CorrelationEngine engine;
  engine.ingest_batch(gputrace::generate_demo_trace("mixed"));
  const auto report = engine.analyze();

  assert(report.bottlenecks.size() == 3);
  const std::string json = gputrace::build_perfetto_json(engine.events(), report);
  assert(json.find("\"traceEvents\"") != std::string::npos);
  assert(json.find("Linux Kernel (eBPF)") != std::string::npos);
  assert(json.find("GPUTrace Diagnosed Idle Bubbles") != std::string::npos);
  assert(json.find("cuda_launch_flow") != std::string::npos);
  assert(json.find("IDLE: ") != std::string::npos);
}

} // namespace

int main() {
  test_latency_percentiles();
  test_cpu_starvation_attribution();
  test_h2d_and_io_attribution();
  test_mixed_and_perfetto_export();
  std::cout << "All GPUTrace tests passed (4/4).\n";
  return 0;
}
