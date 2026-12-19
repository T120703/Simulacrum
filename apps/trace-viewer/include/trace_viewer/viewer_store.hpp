#pragma once

#include "trace_viewer/types.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace trace_viewer {

class ViewerStore {
public:
    explicit ViewerStore(std::string database_path);
    ViewerStore(std::string database_path, std::string artifact_directory);
    ~ViewerStore();

    ViewerStore(const ViewerStore&) = delete;
    ViewerStore& operator=(const ViewerStore&) = delete;

    bool open();
    bool is_open() const;
    std::string error() const;

    std::vector<TraceRecord> traces(std::size_t limit = 100, std::size_t offset = 0) const;
    std::vector<TraceRecord> list_traces(std::size_t limit = 100, std::size_t offset = 0) const;
    int64_t count_traces() const;
    std::optional<TraceRecord> trace(const std::string& trace_id) const;
    std::optional<TraceRecord> get_trace(const std::string& trace_id) const;

    std::vector<NodeRecord> nodes(const std::string& trace_id, std::size_t limit = 1000) const;
    std::vector<NodeRecord> nodes_for_trace(const std::string& trace_id, std::size_t limit = 1000) const;
    int64_t count_nodes(const std::string& trace_id = {}) const;
    std::optional<NodeRecord> node(const std::string& node_id) const;
    std::vector<EdgeRecord> edges(const std::string& trace_id) const;
    std::vector<ItemRefRecord> refs(const std::string& trace_id) const;

    std::optional<GraphRecord> graph(const std::string& trace_id) const;
    std::optional<LineageRecord> lineage(const std::string& node_id) const;

    std::vector<NodeRecord> filter(const TraceFilter& filter) const;
    std::vector<NodeRecord> filter_nodes(const TraceFilter& filter) const;
    TraceStats stats(const TraceFilter& filter = {}) const;
    TraceStats get_stats(const TraceFilter& filter = {}) const;
    std::vector<NodeRecord> tail(std::size_t limit = 50) const;
    std::vector<NodeRecord> tail_nodes(std::size_t limit = 50) const;

    std::optional<ArtifactRecord> artifact(const std::string& artifact_id) const;
    std::optional<ArtifactRecord> read_artifact(const std::string& artifact_id) const;

    FacetValues list_facets() const;

private:
    mutable std::mutex mutex_;
    sqlite3* db_ = nullptr;
    mutable std::string error_;
    std::string database_path_;
    std::string artifact_directory_;
};

} // namespace trace_viewer
