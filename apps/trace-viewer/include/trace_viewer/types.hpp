#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace trace_viewer {

struct TraceRecord {
    std::string trace_id;
    std::string trace_kind;
    std::string cognitive_depth;
    std::string session_id;
    int64_t started_ms = 0;
    int64_t ended_ms = 0;
    std::string status;
    std::string label;
};

struct NodeRecord {
    std::string node_id;
    std::string trace_id;
    int64_t seq_in_trace = 0;
    int64_t ts_ms = 0;
    std::string tag;
    std::string cognitive_depth;
    std::string node_kind;
    std::string summary;
    std::string route;
    std::string intent_tag;
    std::string emotion_tag;
    std::string topic_id;
    int64_t token_count = 0;
    double duration_ms = 0.0;
    nlohmann::json attrs_json = nlohmann::json::object();
    std::string artifact_id;
    std::string artifact_cat;
    std::string artifact_file;
    int64_t artifact_off = 0;
    int64_t artifact_len = 0;
};

struct EdgeRecord {
    int64_t edge_id = 0;
    std::string trace_id;
    std::string from_node;
    std::string to_node;
    std::string rel;
    std::string label;
    int64_t ts_ms = 0;
};

struct ItemRefRecord {
    int64_t id = 0;
    std::string trace_id;
    std::string node_id;
    std::string ref_kind;
    std::string ref_id;
    std::string role;
    double score = 0.0;
};

struct TraceFilter {
    std::optional<int64_t> from_ms;
    std::optional<int64_t> to_ms;
    std::string trace_id;
    std::string session_id;
    std::string trace_kind;
    std::string cognitive_depth;
    std::string tag;
    std::string node_kind;
    std::string route;
    std::string intent_tag;
    std::string emotion_tag;
    std::string topic_id;
    std::string artifact_cat;
    std::string ref_kind;
    std::string ref_id;
    std::string text;
    std::size_t limit = 100;
    std::size_t offset = 0;
};

struct TraceStats {
    int64_t trace_count = 0;
    int64_t node_count = 0;
    int64_t edge_count = 0;
    int64_t ref_count = 0;
    int64_t artifact_count = 0;
    int64_t min_ts_ms = 0;
    int64_t max_ts_ms = 0;
    double duration_ms = 0.0;
    int64_t token_count = 0;
};

struct GraphRecord {
    TraceRecord trace;
    std::vector<NodeRecord> nodes;
    std::vector<EdgeRecord> edges;
};

struct LineageRecord {
    std::vector<NodeRecord> ancestors;
    std::vector<NodeRecord> descendants;
    std::vector<EdgeRecord> edges;
};

struct ArtifactRecord {
    std::string artifact_id;
    std::string trace_id;
    std::string node_id;
    int64_t ts_ms = 0;
    std::string cognitive_depth;
    nlohmann::json payload = nullptr;
};

struct FacetValues {
    std::vector<std::string> trace_kinds;
    std::vector<std::string> cognitive_depths;
    std::vector<std::string> session_ids;
    std::vector<std::string> statuses;
    std::vector<std::string> tags;
    std::vector<std::string> node_kinds;
    std::vector<std::string> routes;
    std::vector<std::string> intent_tags;
    std::vector<std::string> emotion_tags;
    std::vector<std::string> topic_ids;
    std::vector<std::string> artifact_cats;
    std::vector<std::string> ref_kinds;
};

struct DagNodeLayout {
    std::string node_id;
    double x = 0.0;
    double y = 0.0;
    double width = 220.0;
    double height = 96.0;
    int depth = 0;
};

struct AiExportOptions {
    bool include_trace = true;
    bool include_nodes = true;
    bool include_edges = true;
    bool include_refs = true;
    bool include_artifacts = false;
    bool include_lineage = false;
};

// Short aliases for callers that use concise names.
using Trace = TraceRecord;
using TraceSummary = TraceRecord;
using TraceNode = NodeRecord;
using NodeSummary = NodeRecord;
using TraceEdge = EdgeRecord;
using Edge = EdgeRecord;
using ItemRef = ItemRefRecord;
using TraceRef = ItemRefRecord;
using Stats = TraceStats;
using StatsSnapshot = TraceStats;
using Graph = GraphRecord;
using GraphView = GraphRecord;
using Lineage = LineageRecord;
using LineageView = LineageRecord;
using Artifact = ArtifactRecord;
using FilterOptions = TraceFilter;

inline void to_json(nlohmann::json& j, const TraceRecord& v) {
    j = {{"trace_id",v.trace_id},{"trace_kind",v.trace_kind},{"cognitive_depth",v.cognitive_depth},
         {"session_id",v.session_id},{"started_ms",v.started_ms},{"ended_ms",v.ended_ms},
         {"status",v.status},{"label",v.label}};
}
inline void from_json(const nlohmann::json& j, TraceRecord& v) {
    j.at("trace_id").get_to(v.trace_id); j.at("trace_kind").get_to(v.trace_kind);
    v.cognitive_depth=j.value("cognitive_depth",""); v.session_id=j.value("session_id","");
    v.started_ms=j.value("started_ms",int64_t{0}); v.ended_ms=j.value("ended_ms",int64_t{0});
    v.status=j.value("status",""); v.label=j.value("label","");
}
inline void to_json(nlohmann::json& j, const NodeRecord& v) {
    j={{"node_id",v.node_id},{"trace_id",v.trace_id},{"seq_in_trace",v.seq_in_trace},{"ts_ms",v.ts_ms},
       {"tag",v.tag},{"cognitive_depth",v.cognitive_depth},{"node_kind",v.node_kind},{"summary",v.summary},
       {"route",v.route},{"intent_tag",v.intent_tag},{"emotion_tag",v.emotion_tag},{"topic_id",v.topic_id},
       {"token_count",v.token_count},{"duration_ms",v.duration_ms},{"attrs_json",v.attrs_json},
       {"artifact_id",v.artifact_id},{"artifact_cat",v.artifact_cat},{"artifact_file",v.artifact_file},
       {"artifact_off",v.artifact_off},{"artifact_len",v.artifact_len}};
}
inline void from_json(const nlohmann::json& j, EdgeRecord& v) {
    v.edge_id=j.value("edge_id",int64_t{0}); v.trace_id=j.value("trace_id","");
    v.from_node=j.value("from_node",""); v.to_node=j.value("to_node","");
    v.rel=j.value("rel",""); v.label=j.value("label",""); v.ts_ms=j.value("ts_ms",int64_t{0});
}
inline void to_json(nlohmann::json& j, const EdgeRecord& v) {
    j={{"edge_id",v.edge_id},{"trace_id",v.trace_id},{"from_node",v.from_node},{"to_node",v.to_node},
       {"rel",v.rel},{"label",v.label},{"ts_ms",v.ts_ms}};
}
inline void from_json(const nlohmann::json& j, ItemRefRecord& v) {
    v.id=j.value("id",int64_t{0}); v.trace_id=j.value("trace_id",""); v.node_id=j.value("node_id","");
    v.ref_kind=j.value("ref_kind",""); v.ref_id=j.value("ref_id",""); v.role=j.value("role",""); v.score=j.value("score",0.0);
}
inline void to_json(nlohmann::json& j, const ItemRefRecord& v) {
    j={{"id",v.id},{"trace_id",v.trace_id},{"node_id",v.node_id},{"ref_kind",v.ref_kind},
       {"ref_id",v.ref_id},{"role",v.role},{"score",v.score}};
}
inline void from_json(const nlohmann::json& j, TraceStats& v) {
    v.trace_count=j.value("trace_count",int64_t{0}); v.node_count=j.value("node_count",int64_t{0});
    v.edge_count=j.value("edge_count",int64_t{0}); v.ref_count=j.value("ref_count",int64_t{0});
    v.artifact_count=j.value("artifact_count",int64_t{0}); v.min_ts_ms=j.value("min_ts_ms",int64_t{0});
    v.max_ts_ms=j.value("max_ts_ms",int64_t{0}); v.duration_ms=j.value("duration_ms",0.0); v.token_count=j.value("token_count",int64_t{0});
}
inline void from_json(const nlohmann::json& j, NodeRecord& v);
inline void to_json(nlohmann::json& j, const TraceStats& v) {
    j={{"trace_count",v.trace_count},{"node_count",v.node_count},{"edge_count",v.edge_count},
       {"ref_count",v.ref_count},{"artifact_count",v.artifact_count},{"min_ts_ms",v.min_ts_ms},
       {"max_ts_ms",v.max_ts_ms},{"duration_ms",v.duration_ms},{"token_count",v.token_count}};
}
inline void from_json(const nlohmann::json& j, GraphRecord& v) {
    j.at("trace").get_to(v.trace);
    if (j.contains("nodes")) j.at("nodes").get_to(v.nodes);
    if (j.contains("edges")) j.at("edges").get_to(v.edges);
}
inline void to_json(nlohmann::json& j, const GraphRecord& v) {
    j={{"trace",v.trace},{"nodes",v.nodes},{"edges",v.edges}};
}
inline void from_json(const nlohmann::json& j, LineageRecord& v) {
    if (j.contains("ancestors")) j.at("ancestors").get_to(v.ancestors);
    if (j.contains("descendants")) j.at("descendants").get_to(v.descendants);
    if (j.contains("edges")) j.at("edges").get_to(v.edges);
}
inline void to_json(nlohmann::json& j, const LineageRecord& v) {
    j={{"ancestors",v.ancestors},{"descendants",v.descendants},{"edges",v.edges}};
}
inline void from_json(const nlohmann::json& j, ArtifactRecord& v) {
    v.artifact_id=j.value("artifact_id",""); v.trace_id=j.value("trace_id",""); v.node_id=j.value("node_id","");
    v.ts_ms=j.value("ts_ms",int64_t{0}); v.cognitive_depth=j.value("cognitive_depth",""); v.payload=j.value("payload",nullptr);
}
inline void to_json(nlohmann::json& j, const ArtifactRecord& v) {
    j={{"artifact_id",v.artifact_id},{"trace_id",v.trace_id},{"node_id",v.node_id},{"ts_ms",v.ts_ms},
       {"cognitive_depth",v.cognitive_depth},{"payload",v.payload}};
}

inline void from_json(const nlohmann::json& j, NodeRecord& v) {
    v.node_id=j.value("node_id",""); v.trace_id=j.value("trace_id",""); v.seq_in_trace=j.value("seq_in_trace",int64_t{0});
    v.ts_ms=j.value("ts_ms",int64_t{0}); v.tag=j.value("tag",""); v.cognitive_depth=j.value("cognitive_depth","");
    v.node_kind=j.value("node_kind",""); v.summary=j.value("summary",""); v.route=j.value("route","");
    v.intent_tag=j.value("intent_tag",""); v.emotion_tag=j.value("emotion_tag",""); v.topic_id=j.value("topic_id","");
    v.token_count=j.value("token_count",int64_t{0}); v.duration_ms=j.value("duration_ms",0.0);
    v.attrs_json=j.value("attrs_json",nlohmann::json::object()); v.artifact_id=j.value("artifact_id","");
    v.artifact_cat=j.value("artifact_cat",""); v.artifact_file=j.value("artifact_file","");
    v.artifact_off=j.value("artifact_off",int64_t{0}); v.artifact_len=j.value("artifact_len",int64_t{0});
}

} // namespace trace_viewer
