#pragma once

#include <string>
#include <vector>

#include "gputrace/correlator.hpp"
#include "gputrace/events.hpp"

namespace gputrace {

// Exports unified Kernel + CUDA + Inference timeline + diagnosed GPU Idle Bubbles
// as Perfetto-compatible Chrome Trace Event JSON (openable at https://ui.perfetto.dev).
bool export_perfetto_json(const std::string& output_path,
                          const std::vector<TraceEvent>& events,
                          const CorrelationReport& report);

std::string build_perfetto_json(const std::vector<TraceEvent>& events,
                                const CorrelationReport& report);

} // namespace gputrace
