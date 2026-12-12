#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>

#include "gputrace/collectors.hpp"
#include "gputrace/correlator.hpp"
#include "gputrace/perfetto_exporter.hpp"

namespace {

void print_usage() {
  std::cout << "GPUTrace — Linux Kernel + CUDA CUPTI Inference Profiler\n\n"
            << "Usage:\n"
            << "  gputrace demo [--scenario mixed|cpu-starve|h2d-bound|io-stall] [--perfetto <out.json>]\n"
            << "  gputrace analyze <trace.log> [--idle-us <microseconds>] [--perfetto <out.json>]\n"
            << "  gputrace live [--pid <pid>] [--duration <sec>] [--perfetto <out.json>]\n";
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    print_usage();
    return 1;
  }

  const std::string cmd = argv[1];
  std::string scenario = "mixed";
  std::string perfetto_path;
  std::string input_path;
  uint64_t idle_us = 200;
  uint32_t target_pid = 0;
  int duration_sec = 5;

  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--scenario" && i + 1 < argc) {
      scenario = argv[++i];
    } else if (arg == "--perfetto" && i + 1 < argc) {
      perfetto_path = argv[++i];
    } else if (arg == "--idle-us" && i + 1 < argc) {
      idle_us = std::stoull(argv[++i]);
    } else if (arg == "--pid" && i + 1 < argc) {
      target_pid = static_cast<uint32_t>(std::stoul(argv[++i]));
    } else if (arg == "--duration" && i + 1 < argc) {
      duration_sec = std::stoi(argv[++i]);
    } else if (arg == "-h" || arg == "--help") {
      print_usage();
      return 0;
    } else if (cmd == "analyze" && input_path.empty()) {
      input_path = arg;
    }
  }

  gputrace::CorrelatorConfig cfg;
  cfg.idle_gap_threshold_ns = idle_us * 1000ULL;
  gputrace::CorrelationEngine engine(cfg);

  if (cmd == "demo") {
    auto events = gputrace::generate_demo_trace(scenario);
    engine.ingest_batch(events);
  } else if (cmd == "analyze") {
    if (input_path.empty()) {
      std::cerr << "Error: specify an input trace file for `analyze`.\n";
      return 1;
    }
    auto events = gputrace::load_trace_file(input_path);
    if (events.empty()) {
      std::cerr << "Error: no trace events loaded from " << input_path << "\n";
      return 1;
    }
    engine.ingest_batch(events);
  } else if (cmd == "live") {
    gputrace::EbpfCollector ebpf(target_pid);
    gputrace::CuptiCollector cupti;
    if (!ebpf.supported() && !cupti.supported()) {
      std::cerr << "Live capture requires building on Linux with -DGPUTRACE_ENABLE_EBPF=ON "
                   "and/or -DGPUTRACE_ENABLE_CUPTI=ON.\n"
                << "Run `gputrace demo --scenario mixed --perfetto trace.json` to inspect the "
                   "correlation engine and Perfetto output offline.\n";
      return 2;
    }
    auto sink = [&](const gputrace::TraceEvent& ev) { engine.ingest(ev); };
    ebpf.start(sink);
    cupti.start(sink);
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(duration_sec);
    while (std::chrono::steady_clock::now() < end) {
      ebpf.poll_once(100);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    cupti.stop();
    ebpf.stop();
  } else {
    print_usage();
    return 1;
  }

  const auto report = engine.analyze();
  std::cout << gputrace::format_report(report);

  if (!perfetto_path.empty()) {
    if (gputrace::export_perfetto_json(perfetto_path, engine.events(), report)) {
      std::cout << "Exported Perfetto trace to: " << perfetto_path
                << " (open at https://ui.perfetto.dev)\n";
    } else {
      std::cerr << "Failed to write Perfetto trace to " << perfetto_path << "\n";
      return 1;
    }
  }
  return 0;
}
