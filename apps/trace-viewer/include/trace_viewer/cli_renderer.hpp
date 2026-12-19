#pragma once

#include "trace_viewer/types.hpp"

#include <nlohmann/json.hpp>

#include <iostream>
#include <string>
#include <vector>

namespace trace_viewer {

class CliRenderer {
public:
    explicit CliRenderer(std::ostream& out = std::cout);

    void traces(const std::vector<TraceRecord>& values, bool json = false);
    void trace(const TraceRecord& value, bool json = false);
    void nodes(const std::vector<NodeRecord>& values, bool json = false);
    void graph(const GraphRecord& value, bool json = false);
    void lineage(const LineageRecord& value, bool json = false);
    void refs(const std::vector<ItemRefRecord>& values, bool json = false);
    void stats(const TraceStats& value, bool json = false);
    void artifact(const ArtifactRecord& value, bool json = false);
    void error(const std::string& message);

private:
    std::ostream& out_;
};

} // namespace trace_viewer
