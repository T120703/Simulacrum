#include "trace_viewer/export_formatter.hpp"

#include <algorithm>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace trace_viewer {

namespace {

nlohmann::json trace_json(const TraceRecord& trace) {
    nlohmann::json j;
    to_json(j, trace);
    return j;
}

nlohmann::json node_json(const NodeRecord& node) {
    nlohmann::json j;
    to_json(j, node);
    return j;
}

nlohmann::json edge_json(const EdgeRecord& edge) {
    nlohmann::json j;
    to_json(j, edge);
    return j;
}

} // namespace

std::vector<DagNodeLayout> compute_dag_layout(const GraphRecord& graph,
                                               double node_width,
                                               double node_height,
                                               double horizontal_gap,
                                               double vertical_gap) {
    std::unordered_map<std::string, int> depth;
    std::unordered_map<std::string, std::vector<std::string>> outgoing;
    std::unordered_map<std::string, int> indegree;

    for (const auto& node : graph.nodes) {
        depth[node.node_id] = 0;
        indegree[node.node_id] = 0;
    }
    for (const auto& edge : graph.edges) {
        if (indegree.find(edge.to_node) == indegree.end()) indegree[edge.to_node] = 0;
        if (depth.find(edge.from_node) == depth.end()) depth[edge.from_node] = 0;
        if (depth.find(edge.to_node) == depth.end()) depth[edge.to_node] = 0;
        outgoing[edge.from_node].push_back(edge.to_node);
        ++indegree[edge.to_node];
    }

    std::queue<std::string> ready;
    for (const auto& item : indegree) {
        if (item.second == 0) ready.push(item.first);
    }
    std::unordered_set<std::string> visited;
    while (!ready.empty()) {
        const std::string node_id = ready.front();
        ready.pop();
        if (!visited.insert(node_id).second) continue;
        for (const auto& next : outgoing[node_id]) {
            depth[next] = std::max(depth[next], depth[node_id] + 1);
            --indegree[next];
            if (indegree[next] <= 0) ready.push(next);
        }
    }

    // A cycle or malformed graph can leave nodes undiscovered. Process them once
    // at depth zero so layout remains deterministic.
    for (const auto& node : graph.nodes) {
        if (visited.find(node.node_id) == visited.end()) depth[node.node_id] = 0;
    }

    std::unordered_map<int, std::vector<const NodeRecord*>> levels;
    int max_depth = 0;
    for (const auto& node : graph.nodes) {
        const int level = depth[node.node_id];
        levels[level].push_back(&node);
        max_depth = std::max(max_depth, level);
    }

    std::vector<DagNodeLayout> layout;
    layout.reserve(graph.nodes.size());
    for (int level = 0; level <= max_depth; ++level) {
        auto& nodes = levels[level];
        std::sort(nodes.begin(), nodes.end(), [](const NodeRecord* a, const NodeRecord* b) {
            if (a->seq_in_trace != b->seq_in_trace) return a->seq_in_trace < b->seq_in_trace;
            return a->node_id < b->node_id;
        });
        for (std::size_t row = 0; row < nodes.size(); ++row) {
            DagNodeLayout item;
            item.node_id = nodes[row]->node_id;
            item.depth = level;
            item.width = node_width;
            item.height = node_height;
            item.x = static_cast<double>(level) * (node_width + horizontal_gap);
            item.y = static_cast<double>(row) * (node_height + vertical_gap);
            layout.push_back(item);
        }
    }
    return layout;
}

std::string format_trace_for_ai(const ViewerStore& store,
                                const std::string& trace_id,
                                const AiExportOptions& options) {
    nlohmann::json output;
    output["trace_id"] = trace_id;

    if (options.include_trace) {
        const auto trace = store.trace(trace_id);
        output["trace"] = trace ? trace_json(*trace) : nullptr;
    }

    if (options.include_nodes) {
        output["nodes"] = nlohmann::json::array();
        for (const auto& node : store.nodes(trace_id, 1000000)) output["nodes"].push_back(node_json(node));
    }

    if (options.include_edges) {
        output["edges"] = nlohmann::json::array();
        for (const auto& edge : store.edges(trace_id)) output["edges"].push_back(edge_json(edge));
    }

    if (options.include_refs) {
        output["refs"] = nlohmann::json::array();
        for (const auto& ref : store.refs(trace_id)) {
            nlohmann::json j;
            to_json(j, ref);
            output["refs"].push_back(j);
        }
    }

    if (options.include_artifacts) {
        output["artifacts"] = nlohmann::json::array();
        for (const auto& node : store.nodes(trace_id, 1000000)) {
            if (node.artifact_id.empty()) continue;
            const auto artifact = store.artifact(node.artifact_id);
            if (artifact) output["artifacts"].push_back(nlohmann::json{
                {"artifact_id", artifact->artifact_id}, {"trace_id", artifact->trace_id},
                {"node_id", artifact->node_id}, {"payload", artifact->payload}});
        }
    }

    if (options.include_lineage) {
        output["lineage"] = nlohmann::json::object();
        for (const auto& node : store.nodes(trace_id, 1000000)) {
            const auto lineage = store.lineage(node.node_id);
            if (lineage) output["lineage"][node.node_id] = nlohmann::json{
                {"ancestors", *lineage}, {"edges", lineage->edges}};
        }
    }

    return output.dump(2);
}

std::string format_node_for_ai(const ViewerStore& store,
                               const std::string& node_id,
                               const AiExportOptions& options) {
    nlohmann::json output;
    output["node_id"] = node_id;
    const auto node = store.node(node_id);
    output["node"] = node ? node_json(*node) : nullptr;

    if (options.include_lineage) {
        const auto lineage = store.lineage(node_id);
        if (lineage) {
            output["lineage"] = nlohmann::json::object();
            output["lineage"]["ancestors"] = nlohmann::json::array();
            output["lineage"]["descendants"] = nlohmann::json::array();
            output["lineage"]["edges"] = nlohmann::json::array();
            for (const auto& item : lineage->ancestors) output["lineage"]["ancestors"].push_back(node_json(item));
            for (const auto& item : lineage->descendants) output["lineage"]["descendants"].push_back(node_json(item));
            for (const auto& edge : lineage->edges) output["lineage"]["edges"].push_back(edge_json(edge));
        }
    }

    if (options.include_artifacts && node && !node->artifact_id.empty()) {
        const auto artifact = store.artifact(node->artifact_id);
        if (artifact) output["artifact"] = nlohmann::json{
            {"artifact_id", artifact->artifact_id}, {"payload", artifact->payload}};
    }
    return output.dump(2);
}

std::string format_traces_list_for_ai(const ViewerStore& store,
                                      std::size_t limit,
                                      std::size_t offset,
                                      const AiExportOptions& options) {
    nlohmann::json output;
    output["count"] = store.count_traces();
    output["limit"] = limit;
    output["offset"] = offset;
    output["traces"] = nlohmann::json::array();
    for (const auto& trace : store.traces(limit, offset)) {
        nlohmann::json item = trace_json(trace);
        if (options.include_nodes) item["node_count"] = store.count_nodes(trace.trace_id);
        output["traces"].push_back(item);
    }
    return output.dump(2);
}

} // namespace trace_viewer
