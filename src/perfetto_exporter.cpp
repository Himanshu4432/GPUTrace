#include "gputrace/perfetto_exporter.hpp"

#include <fstream>
#include <iomanip>
#include <sstream>

namespace gputrace {

namespace {

std::string json_escape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  return out;
}

int track_pid(EventSource src, EventKind kind) {
  if (src == EventSource::KernelEbpf) return 1;
  if (kind == EventKind::CudaApiLaunch) return 2;
  if (src == EventSource::CudaCupti) return 3;
  return 4;
}

} // namespace

std::string build_perfetto_json(const std::vector<TraceEvent>& events,
                                const CorrelationReport& report) {
  std::ostringstream os;
  os << std::fixed << std::setprecision(3);
  os << "{\"displayTimeUnit\":\"ms\",\"traceEvents\":[\n";

  // Metadata process labels for clean tracks in Perfetto UI
  os << "{\"ph\":\"M\",\"pid\":1,\"name\":\"process_name\",\"args\":{\"name\":\"Linux Kernel (eBPF)\"}},\n";
  os << "{\"ph\":\"M\",\"pid\":2,\"name\":\"process_name\",\"args\":{\"name\":\"CUDA Host Runtime API\"}},\n";
  os << "{\"ph\":\"M\",\"pid\":3,\"name\":\"process_name\",\"args\":{\"name\":\"GPU Execution & PCIe (CUPTI)\"}},\n";
  os << "{\"ph\":\"M\",\"pid\":4,\"name\":\"process_name\",\"args\":{\"name\":\"Inference Server Lifecycle\"}},\n";
  os << "{\"ph\":\"M\",\"pid\":5,\"name\":\"process_name\",\"args\":{\"name\":\"GPUTrace Diagnosed Idle Bubbles\"}}\n";

  const uint64_t origin = report.trace_start_ns;

  for (const auto& ev : events) {
    const double ts_us = static_cast<double>(ev.start_ns >= origin ? ev.start_ns - origin : 0) / 1000.0;
    const double dur_us = static_cast<double>(ev.duration_ns) / 1000.0;
    const int pid = track_pid(ev.source, ev.kind);
    const uint32_t tid = ev.source == EventSource::CudaCupti ? ev.cpu_or_stream : ev.tid;
    const std::string label = ev.name.empty() ? to_string(ev.kind) : ev.name;

    if (ev.duration_ns > 0) {
      os << ",{\"name\":\"" << json_escape(label) << "\",\"cat\":\"" << to_string(ev.kind)
         << "\",\"ph\":\"X\",\"ts\":" << ts_us << ",\"dur\":" << dur_us
         << ",\"pid\":" << pid << ",\"tid\":" << tid
         << ",\"args\":{\"os_pid\":" << ev.pid << ",\"corr_id\":" << ev.correlation_id
         << ",\"req_id\":" << ev.request_id << ",\"bytes\":" << ev.bytes << "}}\n";
    } else {
      os << ",{\"name\":\"" << json_escape(label) << "\",\"cat\":\"" << to_string(ev.kind)
         << "\",\"ph\":\"i\",\"s\":\"t\",\"ts\":" << ts_us
         << ",\"pid\":" << pid << ",\"tid\":" << tid
         << ",\"args\":{\"req_id\":" << ev.request_id << ",\"aux\":" << ev.bytes << "}}\n";
    }

    // Flow link connecting host CUDA API launch -> GPU kernel execution
    if (ev.correlation_id != 0 && ev.kind == EventKind::CudaApiLaunch) {
      os << ",{\"name\":\"cuda_launch_flow\",\"cat\":\"flow\",\"ph\":\"s\",\"id\":"
         << ev.correlation_id << ",\"ts\":" << ts_us << ",\"pid\":2,\"tid\":" << tid << "}\n";
    } else if (ev.correlation_id != 0 && ev.kind == EventKind::CudaKernelExec) {
      os << ",{\"name\":\"cuda_launch_flow\",\"cat\":\"flow\",\"ph\":\"f\",\"bp\":\"e\",\"id\":"
         << ev.correlation_id << ",\"ts\":" << ts_us << ",\"pid\":3,\"tid\":" << tid << "}\n";
    }
  }

  // Emit diagnosed GPU idle bubbles as first-class Perfetto slices
  for (const auto& b : report.idle_bubbles) {
    const double ts_us = static_cast<double>(b.start_ns >= origin ? b.start_ns - origin : 0) / 1000.0;
    const double dur_us = static_cast<double>(b.duration_ns) / 1000.0;
    os << ",{\"name\":\"IDLE: " << json_escape(to_string(b.primary_cause))
       << "\",\"cat\":\"gpu_idle_bubble\",\"ph\":\"X\",\"ts\":" << ts_us
       << ",\"dur\":" << dur_us << ",\"pid\":5,\"tid\":0"
       << ",\"args\":{\"pending_requests\":" << b.pending_requests
       << ",\"evidence\":\"" << json_escape(b.evidence) << "\"}}\n";
  }

  os << "]}\n";
  return os.str();
}

bool export_perfetto_json(const std::string& output_path,
                          const std::vector<TraceEvent>& events,
                          const CorrelationReport& report) {
  std::ofstream out(output_path);
  if (!out.is_open()) return false;
  out << build_perfetto_json(events, report);
  return out.good();
}

} // namespace gputrace
