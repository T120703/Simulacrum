#include "trace_viewer/cli_renderer.hpp"
#include "trace_viewer/time_utils.hpp"

#include <iomanip>

namespace trace_viewer {

CliRenderer::CliRenderer(std::ostream& out) : out_(out) {}

void CliRenderer::traces(const std::vector<TraceRecord>& values, bool json) {
    if(json){nlohmann::json a=nlohmann::json::array();for(const auto&v:values)a.push_back(v);out_<<a.dump(2)<<"\n";return;}
    for(const auto&v:values){out_<<v.trace_id<<" | "<<v.trace_kind<<" | "<<v.cognitive_depth<<" | "<<v.status<<" | "<<format_timestamp(v.started_ms)<<" | "<<v.label<<"\n";}
}
void CliRenderer::trace(const TraceRecord&v,bool json){if(json){out_<<nlohmann::json(v).dump(2)<<"\n";return;}out_<<"trace_id: "<<v.trace_id<<"\ntrace_kind: "<<v.trace_kind<<"\ncognitive_depth: "<<v.cognitive_depth<<"\nsession_id: "<<v.session_id<<"\nstarted_ms: "<<v.started_ms<<"\nended_ms: "<<v.ended_ms<<"\nstatus: "<<v.status<<"\nlabel: "<<v.label<<"\n";}
void CliRenderer::nodes(const std::vector<NodeRecord>&values,bool json){if(json){nlohmann::json a=nlohmann::json::array();for(const auto&v:values)a.push_back(v);out_<<a.dump(2)<<"\n";return;}for(const auto&v:values){out_<<format_timestamp(v.ts_ms)<<" | "<<v.node_id<<" | "<<v.tag<<" | "<<v.cognitive_depth<<" | "<<v.node_kind<<" | "<<v.summary<<"\n";}}
void CliRenderer::graph(const GraphRecord&v,bool json){if(json){out_<<nlohmann::json(v).dump(2)<<"\n";return;}traces({v.trace},false);for(const auto&n:v.nodes)out_<<"N "<<n.node_id<<" "<<n.node_kind<<" "<<n.summary<<"\n";for(const auto&e:v.edges)out_<<"E "<<e.from_node<<" --"<<e.rel<<"--> "<<e.to_node<<"\n";}
void CliRenderer::lineage(const LineageRecord&v,bool json){if(json){out_<<nlohmann::json(v).dump(2)<<"\n";return;}for(const auto&e:v.edges)out_<<e.from_node<<" --"<<e.rel<<"--> "<<e.to_node<<"\n";for(const auto&n:v.ancestors)out_<<"A "<<n.node_id<<" "<<n.summary<<"\n";for(const auto&n:v.descendants)out_<<"D "<<n.node_id<<" "<<n.summary<<"\n";}
void CliRenderer::refs(const std::vector<ItemRefRecord>&values,bool json){if(json){nlohmann::json a=nlohmann::json::array();for(const auto&v:values)a.push_back(v);out_<<a.dump(2)<<"\n";return;}for(const auto&v:values)out_<<v.node_id<<" | "<<v.ref_kind<<" | "<<v.ref_id<<" | "<<v.role<<" | "<<v.score<<"\n";}
void CliRenderer::stats(const TraceStats&v,bool json){if(json){out_<<nlohmann::json(v).dump(2)<<"\n";return;}out_<<"traces="<<v.trace_count<<" nodes="<<v.node_count<<" edges="<<v.edge_count<<" refs="<<v.ref_count<<" artifacts="<<v.artifact_count<<" tokens="<<v.token_count<<" duration_ms="<<v.duration_ms<<"\n";}
void CliRenderer::artifact(const ArtifactRecord&v,bool json){if(json){out_<<nlohmann::json(v).dump(2)<<"\n";return;}out_<<"artifact_id: "<<v.artifact_id<<"\ntrace_id: "<<v.trace_id<<"\nnode_id: "<<v.node_id<<"\npayload: "<<v.payload.dump(2)<<"\n";}
void CliRenderer::error(const std::string&message){out_<<"error: "<<message<<"\n";}

} // namespace trace_viewer
