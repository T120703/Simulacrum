#pragma once

#include "trace_viewer/types.hpp"
#include "trace_viewer/viewer_store.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace trace_viewer {

std::vector<DagNodeLayout> compute_dag_layout(const GraphRecord& graph,
                                               double node_width = 220.0,
                                               double node_height = 96.0,
                                               double horizontal_gap = 80.0,
                                               double vertical_gap = 40.0);

std::string format_trace_for_ai(const ViewerStore& store,
                                const std::string& trace_id,
                                const AiExportOptions& options = {});

std::string format_node_for_ai(const ViewerStore& store,
                               const std::string& node_id,
                               const AiExportOptions& options = {});

std::string format_traces_list_for_ai(const ViewerStore& store,
                                      std::size_t limit = 100,
                                      std::size_t offset = 0,
                                      const AiExportOptions& options = {});

} // namespace trace_viewer
