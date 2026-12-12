// SPDX-License-Identifier: MIT
// Linux CO-RE eBPF collector for GPUTrace: captures CPU run-queue scheduling
// latency, block I/O stalls, and kernel page allocations for inference workers.
#include "vmlinux.h"
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
#include <bpf/bpf_core_read.h>
#include "gputrace_shared.h"

char LICENSE[] SEC("license") = "Dual MIT/GPL";

struct {
  __uint(type, BPF_MAP_TYPE_HASH);
  __uint(max_entries, 4096);
  __type(key, u32); /* tgid (process ID), 0 = trace all */
  __type(value, u8);
} target_pids SEC(".maps");

struct {
  __uint(type, BPF_MAP_TYPE_HASH);
  __uint(max_entries, 32768);
  __type(key, u32); /* tid */
  __type(value, u64); /* wakeup timestamp ns */
} wakeup_ts SEC(".maps");

struct block_req_key {
  u32 dev;
  u64 sector;
};

struct block_req_val {
  u64 issue_ns;
  u32 pid;
  u32 tid;
  u32 bytes;
};

struct {
  __uint(type, BPF_MAP_TYPE_HASH);
  __uint(max_entries, 16384);
  __type(key, struct block_req_key);
  __type(value, struct block_req_val);
} inflight_io SEC(".maps");

struct {
  __uint(type, BPF_MAP_TYPE_RINGBUF);
  __uint(max_entries, 4 * 1024 * 1024);
} events SEC(".maps");

static __always_inline bool should_trace_pid(u32 pid) {
  u32 zero = 0;
  if (bpf_map_lookup_elem(&target_pids, &zero))
    return true;
  return bpf_map_lookup_elem(&target_pids, &pid) != NULL;
}

static __always_inline void emit_event(
    u64 start_ns, u64 duration_ns, u32 pid, u32 tid, u32 kind, u64 aux) {
  struct gputrace_kernel_event *e = bpf_ringbuf_reserve(&events, sizeof(*e), 0);
  if (!e) return;
  e->start_ns = start_ns;
  e->duration_ns = duration_ns;
  e->pid = pid;
  e->tid = tid;
  e->cpu = bpf_get_smp_processor_id();
  e->kind = kind;
  e->aux = aux;
  bpf_get_current_comm(&e->comm, sizeof(e->comm));
  bpf_ringbuf_submit(e, 0);
}

SEC("tp/sched/sched_wakeup")
int handle_sched_wakeup(struct trace_event_raw_sched_wakeup_template *ctx) {
  u32 tid = ctx->pid;
  u64 ts = bpf_ktime_get_ns();
  bpf_map_update_elem(&wakeup_ts, &tid, &ts, BPF_ANY);
  return 0;
}

SEC("tp/sched/sched_wakeup_new")
int handle_sched_wakeup_new(struct trace_event_raw_sched_wakeup_template *ctx) {
  u32 tid = ctx->pid;
  u64 ts = bpf_ktime_get_ns();
  bpf_map_update_elem(&wakeup_ts, &tid, &ts, BPF_ANY);
  return 0;
}

SEC("tp/sched/sched_switch")
int handle_sched_switch(struct trace_event_raw_sched_switch *ctx) {
  u32 next_tid = ctx->next_pid;
  u64 *wake = bpf_map_lookup_elem(&wakeup_ts, &next_tid);
  if (!wake) return 0;

  u64 now = bpf_ktime_get_ns();
  u64 start = *wake;
  bpf_map_delete_elem(&wakeup_ts, &next_tid);

  if (now <= start) return 0;
  u64 delta = now - start;
  /* Filter sub-10us scheduler noise to keep ringbuf overhead negligible */
  if (delta < 10000ULL) return 0;

  u64 pid_tgid = bpf_get_current_pid_tgid();
  u32 pid = (u32)(pid_tgid >> 32);
  if (!should_trace_pid(pid)) return 0;

  emit_event(start, delta, pid, next_tid, GPUTRACE_K_SCHED_RUNQ_WAIT, 0);
  return 0;
}

SEC("tp/block/block_rq_issue")
int handle_block_rq_issue(struct trace_event_raw_block_rq *ctx) {
  u64 pid_tgid = bpf_get_current_pid_tgid();
  u32 pid = (u32)(pid_tgid >> 32);
  if (!should_trace_pid(pid)) return 0;

  struct block_req_key key = {
      .dev = ctx->dev,
      .sector = ctx->sector,
  };
  struct block_req_val val = {
      .issue_ns = bpf_ktime_get_ns(),
      .pid = pid,
      .tid = (u32)pid_tgid,
      .bytes = ctx->bytes,
  };
  bpf_map_update_elem(&inflight_io, &key, &val, BPF_ANY);
  return 0;
}

SEC("tp/block/block_rq_complete")
int handle_block_rq_complete(struct trace_event_raw_block_rq_completion *ctx) {
  struct block_req_key key = {
      .dev = ctx->dev,
      .sector = ctx->sector,
  };
  struct block_req_val *val = bpf_map_lookup_elem(&inflight_io, &key);
  if (!val) return 0;

  u64 now = bpf_ktime_get_ns();
  u64 start = val->issue_ns;
  u32 pid = val->pid;
  u32 tid = val->tid;
  u32 bytes = val->bytes;
  bpf_map_delete_elem(&inflight_io, &key);

  if (now > start) {
    emit_event(start, now - start, pid, tid, GPUTRACE_K_BLOCK_IO, bytes);
  }
  return 0;
}

SEC("tp/kmem/mm_page_alloc")
int handle_mm_page_alloc(struct trace_event_raw_mm_page_alloc *ctx) {
  u64 pid_tgid = bpf_get_current_pid_tgid();
  u32 pid = (u32)(pid_tgid >> 32);
  if (!should_trace_pid(pid)) return 0;

  /* Track high-order allocations (order >= 3, >= 32 KiB) linked to buffer churn */
  if (ctx->order < 3) return 0;
  emit_event(bpf_ktime_get_ns(), 0, pid, (u32)pid_tgid, GPUTRACE_K_PAGE_ALLOC, ctx->order);
  return 0;
}
