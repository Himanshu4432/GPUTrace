#ifndef GPUTRACE_SHARED_H
#define GPUTRACE_SHARED_H

#ifdef __BPF__
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
#else
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#endif

enum gputrace_kernel_event_kind {
  GPUTRACE_K_SCHED_RUNQ_WAIT = 1,
  GPUTRACE_K_BLOCK_IO = 2,
  GPUTRACE_K_PAGE_ALLOC = 3,
};

/* Packed fixed-size record streamed from Linux eBPF ringbuf to C++ correlator */
struct gputrace_kernel_event {
  u64 start_ns;
  u64 duration_ns;
  u32 pid;
  u32 tid;
  u32 cpu;
  u32 kind;
  u64 aux; /* bytes for block I/O, order for page alloc, prev_state for sched */
  char comm[16];
};

#endif /* GPUTRACE_SHARED_H */
