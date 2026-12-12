#include "gputrace/collectors.hpp"

#include <fstream>
#include <sstream>
#include <unordered_map>

namespace gputrace {

namespace {

EventKind parse_kind(const std::string& s) {
  if (s == "sched_runq_wait") return EventKind::SchedRunqWait;
  if (s == "block_io") return EventKind::BlockIo;
  if (s == "page_alloc") return EventKind::PageAlloc;
  if (s == "cuda_api_launch") return EventKind::CudaApiLaunch;
  if (s == "cuda_kernel_exec") return EventKind::CudaKernelExec;
  if (s == "cuda_memcpy_h2d") return EventKind::CudaMemcpyH2D;
  if (s == "cuda_memcpy_d2h") return EventKind::CudaMemcpyD2H;
  if (s == "request_queued") return EventKind::RequestQueued;
  if (s == "prefill_start") return EventKind::PrefillStart;
  if (s == "first_token") return EventKind::FirstToken;
  if (s == "decode_token") return EventKind::DecodeToken;
  return EventKind::RequestComplete;
}

EventSource source_for_kind(EventKind kind) {
  switch (kind) {
    case EventKind::SchedRunqWait:
    case EventKind::BlockIo:
    case EventKind::PageAlloc:
      return EventSource::KernelEbpf;
    case EventKind::CudaApiLaunch:
    case EventKind::CudaKernelExec:
    case EventKind::CudaMemcpyH2D:
    case EventKind::CudaMemcpyD2H:
      return EventSource::CudaCupti;
    default:
      return EventSource::InferenceServer;
  }
}

} // namespace

// Loads simple whitespace-delimited key=value trace lines:
// kind=cuda_kernel_exec start_ns=1000 duration_ns=500000 pid=4200 tid=4201 stream=0 corr=1 req=1 name=paged_attn
std::vector<TraceEvent> load_trace_file(const std::string& path) {
  std::vector<TraceEvent> out;
  std::ifstream in(path);
  if (!in.is_open()) return out;

  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream iss(line);
    std::string token;
    TraceEvent ev;
    bool has_kind = false;
    while (iss >> token) {
      const auto eq = token.find('=');
      if (eq == std::string::npos) continue;
      const std::string k = token.substr(0, eq);
      const std::string v = token.substr(eq + 1);
      if (k == "kind") {
        ev.kind = parse_kind(v);
        ev.source = source_for_kind(ev.kind);
        has_kind = true;
      } else if (k == "start_ns") {
        ev.start_ns = std::stoull(v);
      } else if (k == "duration_ns") {
        ev.duration_ns = std::stoull(v);
      } else if (k == "pid") {
        ev.pid = static_cast<uint32_t>(std::stoul(v));
      } else if (k == "tid") {
        ev.tid = static_cast<uint32_t>(std::stoul(v));
      } else if (k == "cpu" || k == "stream") {
        ev.cpu_or_stream = static_cast<uint32_t>(std::stoul(v));
      } else if (k == "corr") {
        ev.correlation_id = std::stoull(v);
      } else if (k == "req") {
        ev.request_id = std::stoull(v);
      } else if (k == "bytes") {
        ev.bytes = std::stoull(v);
      } else if (k == "name") {
        ev.name = v;
      }
    }
    if (has_kind) out.push_back(std::move(ev));
  }
  return out;
}

std::vector<TraceEvent> generate_demo_trace(const std::string& scenario) {
  std::vector<TraceEvent> evs;
  const uint32_t pid = 4200;
  const uint32_t worker_tid = 4201;
  uint64_t t = 1'000'000'000ULL; // 1.000s monotonic baseline
  uint64_t corr = 1;

  auto emit_kernel = [&](uint64_t start, uint64_t dur_ns, uint64_t launch_delay_ns,
                         uint64_t req_id, const std::string& name) {
    const uint64_t id = corr++;
    evs.push_back({start > launch_delay_ns ? start - launch_delay_ns : start, 18'000, pid,
                   worker_tid, 0, id, req_id, 0, EventSource::CudaCupti,
                   EventKind::CudaApiLaunch, "cudaLaunchKernel(" + name + ")"});
    evs.push_back({start, dur_ns, pid, worker_tid, 0, id, req_id, 0, EventSource::CudaCupti,
                   EventKind::CudaKernelExec, name});
  };

  // Queue 2 concurrent inference requests
  evs.push_back({t, 0, pid, worker_tid, 0, 0, 1, 0, EventSource::InferenceServer,
                 EventKind::RequestQueued, "req#1_queued"});
  evs.push_back({t + 300'000, 0, pid, worker_tid, 0, 0, 2, 0, EventSource::InferenceServer,
                 EventKind::RequestQueued, "req#2_queued"});

  // Prefill kernels for request 1
  evs.push_back({t + 50'000, 0, pid, worker_tid, 0, 0, 1, 0, EventSource::InferenceServer,
                 EventKind::PrefillStart, "req#1_prefill"});
  emit_kernel(t + 100'000, 1'800'000, 32'000, 1, "flash_prefill_attn");
  t += 1'900'000;

  // Step through 8 decode steps, injecting realistic kernel/PCIe/NVMe bottlenecks by scenario
  for (int step = 0; step < 8; ++step) {
    const uint64_t req = (step % 2 == 0) ? 1 : 2;
    const bool inject_cpu = (scenario == "cpu-starve") || (scenario == "mixed" && step % 3 == 0);
    const bool inject_h2d = (scenario == "h2d-bound") || (scenario == "mixed" && step % 3 == 1);
    const bool inject_io = (scenario == "io-stall") || (scenario == "mixed" && step % 3 == 2);

    if (inject_cpu) {
      // Inference worker gets preempted by noisy CPU neighbor and waits in Linux run-queue
      const uint64_t wait_ns = 1'650'000 + static_cast<uint64_t>(step) * 140'000;
      evs.push_back({t + 20'000, wait_ns, pid, worker_tid, 3, 0, req, 0,
                     EventSource::KernelEbpf, EventKind::SchedRunqWait, "infer_worker_runq"});
      t += wait_ns + 60'000;
    } else if (inject_h2d) {
      // Host-to-device KV block / input batch PCIe transfer stalls next kernel launch
      const uint64_t copy_ns = 920'000 + static_cast<uint64_t>(step) * 80'000;
      evs.push_back({t + 15'000, copy_ns, pid, worker_tid, 1, corr++, req, 32ULL * 1024 * 1024,
                     EventSource::CudaCupti, EventKind::CudaMemcpyH2D, "kv_block_H2D_32MB"});
      t += copy_ns + 40'000;
    } else if (inject_io) {
      // NVMe KV-cache offload page-in stalls the host scheduler thread
      const uint64_t io_ns = 1'350'000 + static_cast<uint64_t>(step) * 90'000;
      evs.push_back({t + 10'000, io_ns, pid, worker_tid, 2, 0, req, 4ULL * 1024 * 1024,
                     EventSource::KernelEbpf, EventKind::BlockIo, "nvme0n1_kv_read"});
      t += io_ns + 50'000;
    } else {
      t += 45'000;
    }

    // Back-to-back GPU kernels for one decode iteration
    emit_kernel(t, 420'000, 28'000, req, "rmsnorm_rope_fused");
    t += 445'000;
    emit_kernel(t, 1'150'000, 24'000, req, "paged_decode_attn");
    t += 1'180'000;
    emit_kernel(t, 680'000, 26'000, req, "mlp_gemv_fp16");
    t += 700'000;

    if (step == 0) {
      evs.push_back({t, 0, pid, worker_tid, 0, 0, 1, 0, EventSource::InferenceServer,
                     EventKind::FirstToken, "req#1_ttft"});
    } else if (step == 1) {
      evs.push_back({t, 0, pid, worker_tid, 0, 0, 2, 0, EventSource::InferenceServer,
                     EventKind::FirstToken, "req#2_ttft"});
    } else {
      evs.push_back({t, 0, pid, worker_tid, 0, 0, req, 0, EventSource::InferenceServer,
                     EventKind::DecodeToken, "decode_token"});
    }
  }

  evs.push_back({t + 50'000, 0, pid, worker_tid, 0, 0, 1, 0, EventSource::InferenceServer,
                 EventKind::RequestComplete, "req#1_done"});
  evs.push_back({t + 60'000, 0, pid, worker_tid, 0, 0, 2, 0, EventSource::InferenceServer,
                 EventKind::RequestComplete, "req#2_done"});

  return evs;
}

} // namespace gputrace
