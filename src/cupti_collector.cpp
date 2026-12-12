#include "gputrace/collectors.hpp"

#ifdef GPUTRACE_ENABLE_CUPTI
#include <cupti.h>
#include <cstdlib>

namespace gputrace {

namespace {
EventCallback g_cupti_cb;

void CUPTIAPI buffer_requested(uint8_t** buffer, size_t* size, size_t* max_num_records) {
  constexpr size_t kBufSize = 256 * 1024;
  *buffer = static_cast<uint8_t*>(std::aligned_alloc(8, kBufSize));
  *size = kBufSize;
  *max_num_records = 0;
}

void CUPTIAPI buffer_completed(CUcontext, uint32_t, uint8_t* buffer, size_t, size_t valid_size) {
  CUpti_Activity* record = nullptr;
  while (cuptiActivityGetNextRecord(buffer, valid_size, &record) == CUPTI_SUCCESS) {
    if (!g_cupti_cb) continue;
    TraceEvent ev;
    ev.source = EventSource::CudaCupti;

    if (record->kind == CUPTI_ACTIVITY_KIND_CONCURRENT_KERNEL) {
      const auto* k = reinterpret_cast<const CUpti_ActivityKernel8*>(record);
      ev.kind = EventKind::CudaKernelExec;
      ev.start_ns = k->start;
      ev.duration_ns = k->end > k->start ? (k->end - k->start) : 0;
      ev.correlation_id = k->correlationId;
      ev.cpu_or_stream = k->streamId;
      ev.name = k->name ? k->name : "cuda_kernel";
      g_cupti_cb(ev);
    } else if (record->kind == CUPTI_ACTIVITY_KIND_MEMCPY) {
      const auto* m = reinterpret_cast<const CUpti_ActivityMemcpy5*>(record);
      ev.kind = m->copyKind == CUPTI_ACTIVITY_MEMCPY_KIND_HTOD ? EventKind::CudaMemcpyH2D
                                                               : EventKind::CudaMemcpyD2H;
      ev.start_ns = m->start;
      ev.duration_ns = m->end > m->start ? (m->end - m->start) : 0;
      ev.correlation_id = m->correlationId;
      ev.cpu_or_stream = m->streamId;
      ev.bytes = m->bytes;
      ev.name = ev.kind == EventKind::CudaMemcpyH2D ? "cudaMemcpyAsync_H2D" : "cudaMemcpyAsync_D2H";
      g_cupti_cb(ev);
    } else if (record->kind == CUPTI_ACTIVITY_KIND_RUNTIME) {
      const auto* api = reinterpret_cast<const CUpti_ActivityAPI*>(record);
      ev.kind = EventKind::CudaApiLaunch;
      ev.start_ns = api->start;
      ev.duration_ns = api->end > api->start ? (api->end - api->start) : 0;
      ev.correlation_id = api->correlationId;
      ev.tid = api->threadId;
      ev.name = "cudaLaunchKernel";
      g_cupti_cb(ev);
    }
  }
  std::free(buffer);
}
} // namespace

CuptiCollector::~CuptiCollector() { stop(); }
bool CuptiCollector::supported() const { return true; }

bool CuptiCollector::start(EventCallback cb) {
  g_cupti_cb = std::move(cb);
  if (cuptiActivityRegisterCallbacks(buffer_requested, buffer_completed) != CUPTI_SUCCESS) {
    return false;
  }
  cuptiActivityEnable(CUPTI_ACTIVITY_KIND_CONCURRENT_KERNEL);
  cuptiActivityEnable(CUPTI_ACTIVITY_KIND_MEMCPY);
  cuptiActivityEnable(CUPTI_ACTIVITY_KIND_RUNTIME);
  running_ = true;
  return true;
}

void CuptiCollector::flush() {
  if (running_) cuptiActivityFlushAll(0);
}

void CuptiCollector::stop() {
  if (!running_) return;
  flush();
  cuptiActivityDisable(CUPTI_ACTIVITY_KIND_CONCURRENT_KERNEL);
  cuptiActivityDisable(CUPTI_ACTIVITY_KIND_MEMCPY);
  cuptiActivityDisable(CUPTI_ACTIVITY_KIND_RUNTIME);
  running_ = false;
  g_cupti_cb = nullptr;
}

} // namespace gputrace
#else
namespace gputrace {

CuptiCollector::~CuptiCollector() = default;
bool CuptiCollector::supported() const { return false; }
bool CuptiCollector::start(EventCallback cb) {
  cb_ = std::move(cb);
  return false;
}
void CuptiCollector::flush() {}
void CuptiCollector::stop() {}

} // namespace gputrace
#endif
