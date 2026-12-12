#include "gputrace/collectors.hpp"

#ifdef GPUTRACE_ENABLE_EBPF
#include <bpf/libbpf.h>
#include <bpf/bpf.h>
#include "gputrace_shared.h"
#include "gputrace.skel.h"

namespace gputrace {

struct EbpfState {
  struct gputrace_bpf* skel = nullptr;
  struct ring_buffer* rb = nullptr;
  EventCallback cb;
};

static int handle_rb_event(void* ctx, void* data, size_t data_sz) {
  if (data_sz < sizeof(gputrace_kernel_event)) return 0;
  auto* state = static_cast<EbpfState*>(ctx);
  const auto* k = static_cast<const gputrace_kernel_event*>(data);

  TraceEvent ev;
  ev.start_ns = k->start_ns;
  ev.duration_ns = k->duration_ns;
  ev.pid = k->pid;
  ev.tid = k->tid;
  ev.cpu_or_stream = k->cpu;
  ev.bytes = k->aux;
  ev.source = EventSource::KernelEbpf;
  ev.name = std::string(k->comm, strnlen(k->comm, sizeof(k->comm)));

  switch (k->kind) {
    case GPUTRACE_K_SCHED_RUNQ_WAIT: ev.kind = EventKind::SchedRunqWait; break;
    case GPUTRACE_K_BLOCK_IO: ev.kind = EventKind::BlockIo; break;
    case GPUTRACE_K_PAGE_ALLOC: ev.kind = EventKind::PageAlloc; break;
    default: return 0;
  }
  if (state->cb) state->cb(ev);
  return 0;
}

EbpfCollector::~EbpfCollector() { stop(); }

bool EbpfCollector::supported() const { return true; }

bool EbpfCollector::start(EventCallback cb) {
  auto* state = new EbpfState();
  state->cb = std::move(cb);
  state->skel = gputrace_bpf__open_and_load();
  if (!state->skel) {
    delete state;
    return false;
  }
  uint8_t one = 1;
  uint32_t key = target_pid_;
  bpf_map__update_elem(state->skel->maps.target_pids, &key, sizeof(key), &one, sizeof(one), BPF_ANY);

  if (gputrace_bpf__attach(state->skel) != 0) {
    gputrace_bpf__destroy(state->skel);
    delete state;
    return false;
  }
  state->rb = ring_buffer__new(bpf_map__fd(state->skel->maps.events), handle_rb_event, state, nullptr);
  if (!state->rb) {
    gputrace_bpf__destroy(state->skel);
    delete state;
    return false;
  }
  impl_ = state;
  return true;
}

void EbpfCollector::poll_once(int timeout_ms) {
  if (!impl_) return;
  auto* state = static_cast<EbpfState*>(impl_);
  ring_buffer__poll(state->rb, timeout_ms);
}

void EbpfCollector::stop() {
  if (!impl_) return;
  auto* state = static_cast<EbpfState*>(impl_);
  if (state->rb) ring_buffer__free(state->rb);
  if (state->skel) gputrace_bpf__destroy(state->skel);
  delete state;
  impl_ = nullptr;
}

} // namespace gputrace
#else
namespace gputrace {

EbpfCollector::~EbpfCollector() = default;
bool EbpfCollector::supported() const { return false; }
bool EbpfCollector::start(EventCallback cb) {
  cb_ = std::move(cb);
  return false;
}
void EbpfCollector::poll_once(int) {}
void EbpfCollector::stop() {}

} // namespace gputrace
#endif
