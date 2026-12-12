#pragma once

#include <cstdint>
#include <string>

namespace gputrace {

enum class EventSource : uint8_t {
  KernelEbpf,
  CudaCupti,
  InferenceServer,
};

enum class EventKind : uint8_t {
  // Linux kernel (eBPF)
  SchedRunqWait,
  BlockIo,
  PageAlloc,
  // CUDA / CUPTI
  CudaApiLaunch,
  CudaKernelExec,
  CudaMemcpyH2D,
  CudaMemcpyD2H,
  // Inference server lifecycle
  RequestQueued,
  PrefillStart,
  FirstToken,
  DecodeToken,
  RequestComplete,
};

struct TraceEvent {
  uint64_t start_ns = 0;
  uint64_t duration_ns = 0;
  uint32_t pid = 0;
  uint32_t tid = 0;
  uint32_t cpu_or_stream = 0;
  uint64_t correlation_id = 0; // links CUDA API launch -> GPU kernel/memcpy
  uint64_t request_id = 0;     // inference request identifier
  uint64_t bytes = 0;          // transfer/IO bytes or alloc order
  EventSource source = EventSource::KernelEbpf;
  EventKind kind = EventKind::SchedRunqWait;
  std::string name;
};

enum class BottleneckCause : uint8_t {
  CpuSchedStarvation,
  HostToDeviceTransfer,
  DiskIoStall,
  CudaLaunchOverhead,
  HostMemoryAlloc,
  UnknownHostGap,
};

inline const char* to_string(EventKind kind) {
  switch (kind) {
    case EventKind::SchedRunqWait: return "sched_runq_wait";
    case EventKind::BlockIo: return "block_io";
    case EventKind::PageAlloc: return "page_alloc";
    case EventKind::CudaApiLaunch: return "cuda_api_launch";
    case EventKind::CudaKernelExec: return "cuda_kernel_exec";
    case EventKind::CudaMemcpyH2D: return "cuda_memcpy_h2d";
    case EventKind::CudaMemcpyD2H: return "cuda_memcpy_d2h";
    case EventKind::RequestQueued: return "request_queued";
    case EventKind::PrefillStart: return "prefill_start";
    case EventKind::FirstToken: return "first_token";
    case EventKind::DecodeToken: return "decode_token";
    case EventKind::RequestComplete: return "request_complete";
  }
  return "unknown";
}

inline const char* to_string(BottleneckCause cause) {
  switch (cause) {
    case BottleneckCause::CpuSchedStarvation: return "CPU Scheduling Starvation (Linux runq)";
    case BottleneckCause::HostToDeviceTransfer: return "Host-to-Device PCIe Transfer (H2D)";
    case BottleneckCause::DiskIoStall: return "Disk / NVMe I/O Stall (KV/Weight load)";
    case BottleneckCause::CudaLaunchOverhead: return "CUDA Kernel Launch Queue Delay";
    case BottleneckCause::HostMemoryAlloc: return "Host Kernel Page Allocation Burst";
    case BottleneckCause::UnknownHostGap: return "Unattributed Host Stall (Lock/Tokenizer)";
  }
  return "Unknown";
}

} // namespace gputrace
