# GPUTrace

**Linux Kernel (eBPF) + CUDA CUPTI Inference Profiler**

GPUTrace answers a hard systems question in LLM serving:

> **Why is the GPU sitting idle while my inference server has pending requests?**

Instead of inspecting CPU scheduling, NVMe I/O, CUDA launches, and LLM request timelines in separate tools, GPUTrace aligns all three streams onto one monotonic clock, detects GPU idle bubbles while requests are queued, attributes each bubble to its root cause, and exports a unified trace directly to **Perfetto** (`ui.perfetto.dev`).

---

## Architecture

```
┌────────────────────┐   ┌────────────────────┐   ┌──────────────────────┐
│ Linux eBPF Probes  │   │ NVIDIA CUPTI API   │   │ Inference Telemetry  │
│ · sched_wakeup/sw  │   │ · Kernel Exec      │   │ · Request Queued     │
│ · block_rq_issue/c │   │ · Memcpy H2D / D2H │   │ · Prefill / TTFT     │
│ · mm_page_alloc    │   │ · Runtime Launch   │   │ · Decode Tokens (ITL)│
└─────────┬──────────┘   └─────────┬──────────┘   └──────────┬───────────┘
          │ BPF ringbuf            │ Activity buffer         │ Trace stream
          └────────────────────────┼─────────────────────────┘
                                   ▼
                 ┌───────────────────────────────────┐
                 │  C++20 Event Correlation Engine   │
                 │  · Monotonic timeline alignment   │
                 │  · GPU idle-while-pending finder  │
                 │  · Overlapping bottleneck scorer  │
                 │  · P50 / P95 / P99 latency stats  │
                 └─────────┬───────────────┬─────────┘
                           ▼               ▼
              ┌──────────────────┐   ┌──────────────────────┐
              │ Bottleneck CLI   │   │ Perfetto Chrome JSON │
              │ Diagnosis Report │   │ + CUDA launch flows  │
              └──────────────────┘   └──────────────────────┘
```

## Capabilities

- **Linux CO-RE eBPF Collector (`ebpf/gputrace.bpf.c`):** Tracks CPU run-queue scheduling latency (`sched_wakeup` → `sched_switch`), block/NVMe I/O latency (`block_rq_issue` → `block_rq_complete`), and high-order page allocations (`mm_page_alloc`) streamed over a zero-copy BPF ring buffer.
- **CUDA CUPTI Activity Collector (`src/cupti_collector.cpp`):** Captures concurrent GPU kernels, PCIe H2D/D2H memory transfers, and host `cudaLaunchKernel` calls linked by `correlationId`.
- **GPU Idle-Gap Root-Cause Attribution (`src/correlator.cpp`):** Identifies every GPU idle gap above threshold while inference requests are pending and classifies the dominant cause:
  - `CpuSchedStarvation` (inference feeder thread stalled in Linux run-queue)
  - `HostToDeviceTransfer` (PCIe H2D KV-cache / batch upload stall)
  - `DiskIoStall` (NVMe KV offload or model weight read stall)
  - `CudaLaunchOverhead` (runtime launch queue latency)
  - `HostMemoryAlloc` (kernel page allocation burst)
- **Percentile Breakdown:** Computes P50, P95, P99, and max latency for CPU runq wait, CUDA launch delay, PCIe H2D copy, Block I/O, Time-to-First-Token (TTFT), and Inter-Token Latency (ITL).
- **Perfetto Export (`src/perfetto_exporter.cpp`):** Emits multi-track Chrome Trace Event JSON with causality flow arrows linking `cudaLaunchKernel` to GPU execution plus a dedicated **Diagnosed Idle Bubbles** track.

## Build & Run

### Quick build (Linux / macOS / MinGW Windows)
```bash
make test
make
./gputrace demo --scenario mixed --perfetto mixed.trace.json
```

### CMake build with live Linux eBPF + NVIDIA CUPTI
```bash
# On Linux with kernel BTF, libbpf, and CUDA Toolkit installed:
make ebpf
cmake -S . -B build -DGPUTRACE_ENABLE_EBPF=ON -DGPUTRACE_ENABLE_CUPTI=ON
cmake --build build -j
sudo ./build/gputrace live --pid <server_pid> --duration 10 --perfetto live.trace.json
```

### Analyze captured trace files
```bash
./gputrace analyze capture.log --idle-us 200 --perfetto analyzed.trace.json
```

Open any exported `.trace.json` file directly in [ui.perfetto.dev](https://ui.perfetto.dev).

## Related Projects
- **[Inferloom](https://github.com/Himanshu4432/Inferloom)** — C++/CUDA LLM inference engine (target workload)
- **[FluxSched](https://github.com/Himanshu4432/FluxSched)** — GPU-aware Linux `sched_ext` CPU scheduler addressing CPU feeder starvation surfaced by GPUTrace

## License
MIT — Himanshu Kumar Suman
