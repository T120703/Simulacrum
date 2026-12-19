#include "trace_viewer_app.hpp"

#include "trace_viewer/export_formatter.hpp"

#include <imgui.h>
#include <imnodes.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <unordered_map>

namespace trace_viewer {

TraceViewerApp::TraceViewerApp(GLFWwindow* window, std::string database_path)
    : window_(window), database_path_(std::move(database_path)), store_(database_path_) {
    if (!store_.open()) status_ = store_.error();
}

namespace {
int node_id(const std::string& value) {
    uint32_t hash = 2166136261u;
    for (unsigned char c : value) {
        hash ^= c;
        hash *= 16777619u;
    }
    return static_cast<int>(hash & 0x7fffffff);
}
}

void TraceViewerApp::draw_trace_list() {
    ImGui::Begin("Traces");
    const auto traces = store_.traces(500, 0);
    ImGui::TextUnformatted(status_.empty() ? "Read-only database" : status_.c_str());
    ImGui::Text("Traces: %lld  Nodes: %lld", static_cast<long long>(store_.count_traces()),
                static_cast<long long>(store_.count_nodes()));
    ImGui::Separator();

    for (const auto& trace : traces) {
        const bool selected = selected_trace_id_ == trace.trace_id;
        const std::string label = trace.label.empty() ? trace.trace_id : trace.label;
        if (ImGui::Selectable(label.c_str(), selected)) {
            selected_trace_id_ = trace.trace_id;
            selected_node_id_.clear();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s | %s | %s", trace.trace_id.c_str(), trace.trace_kind.c_str(), trace.status.c_str());
    }
    ImGui::End();
}

void TraceViewerApp::draw_graph() {
    ImGui::Begin("Trace DAG");
    if (selected_trace_id_.empty()) {
        ImGui::TextUnformatted("Select a trace.");
        ImGui::End();
        return;
    }

    const auto graph = store_.graph(selected_trace_id_);
    if (!graph) {
        ImGui::TextUnformatted("Trace graph unavailable.");
        ImGui::End();
        return;
    }

    ImNodes::BeginNodeEditor();
    const auto layout = compute_dag_layout(*graph, 220.0, 96.0, 100.0, 48.0);
    std::unordered_map<std::string, int> node_ids;

    for (const auto& item : layout) {
        const NodeRecord* record = nullptr;
        for (const auto& candidate : graph->nodes) {
            if (candidate.node_id == item.node_id) { record = &candidate; break; }
        }
        if (!record) continue;

        const int id = node_id(item.node_id);
        node_ids[item.node_id] = id;
        ImNodes::SetNodeGridSpacePos(id, ImVec2(static_cast<float>(item.x), static_cast<float>(item.y)));
        ImNodes::BeginNode(id);
        ImNodes::BeginNodeTitleBar();
        ImGui::TextUnformatted(record->node_kind.empty() ? record->node_id.c_str() : record->node_kind.c_str());
        ImNodes::EndNodeTitleBar();

        ImNodes::BeginInputAttribute(id * 2 + 1);
        ImGui::TextWrapped("%s", record->summary.c_str());
        ImNodes::EndInputAttribute();

        ImNodes::BeginOutputAttribute(id * 2 + 2);
        ImGui::Text("%s", record->tag.c_str());
        ImNodes::EndOutputAttribute();
        ImNodes::EndNode();

        if (ImGui::IsItemClicked()) selected_node_id_ = record->node_id;
    }

    int link_id = 1;
    for (const auto& edge : graph->edges) {
        auto from = node_ids.find(edge.from_node);
        auto to = node_ids.find(edge.to_node);
        if (from != node_ids.end() && to != node_ids.end()) {
            ImNodes::Link(link_id++, from->second * 2 + 2, to->second * 2 + 1);
        }
    }

    ImNodes::MiniMap(0.18f, ImNodesMiniMapLocation_BottomRight);
    ImNodes::EndNodeEditor();

    const int selected_count = ImNodes::NumSelectedNodes();
    int selected_node = 0;
    if (selected_count == 1) {
        ImNodes::GetSelectedNodes(&selected_node);
        for (const auto& node : graph->nodes) {
            if (node_id(node.node_id) == selected_node) { selected_node_id_ = node.node_id; break; }
        }
    }
    ImGui::End();
}

void TraceViewerApp::draw_details() {
    ImGui::Begin("Details");
    if (selected_node_id_.empty()) {
        ImGui::TextUnformatted("Select a node.");
    } else {
        const auto node = store_.node(selected_node_id_);
        if (node) {
            ImGui::Text("Node: %s", node->node_id.c_str());
            ImGui::Text("Kind: %s", node->node_kind.c_str());
            ImGui::Text("Tag: %s", node->tag.c_str());
            ImGui::Text("Route: %s", node->route.c_str());
            ImGui::Text("Depth: %s", node->cognitive_depth.c_str());
            ImGui::Separator();
            ImGui::TextWrapped("%s", node->summary.c_str());
            ImGui::Separator();
            ImGui::Text("Sequence: %lld", static_cast<long long>(node->seq_in_trace));
            ImGui::Text("Tokens: %lld", static_cast<long long>(node->token_count));
            ImGui::Text("Duration: %.2f ms", node->duration_ms);

            if (!node->artifact_id.empty()) {
                if (ImGui::CollapsingHeader("Artifact")) {
                    const auto artifact = store_.artifact(node->artifact_id);
                    if (artifact) {
                        ImGui::Text("Artifact: %s", artifact->artifact_id.c_str());
                        ImGui::TextUnformatted(artifact->payload.dump(2).c_str());
                    }
                }
            }
        }
    }
    ImGui::End();
}

void TraceViewerApp::draw_export() {
    ImGui::Begin("Copy for AI");
    static AiExportOptions options;
    ImGui::Checkbox("Trace", &options.include_trace);
    ImGui::SameLine(); ImGui::Checkbox("Nodes", &options.include_nodes);
    ImGui::SameLine(); ImGui::Checkbox("Edges", &options.include_edges);
    ImGui::Checkbox("References", &options.include_refs);
    ImGui::SameLine(); ImGui::Checkbox("Artifacts", &options.include_artifacts);
    ImGui::SameLine(); ImGui::Checkbox("Lineage", &options.include_lineage);

    if (ImGui::Button("Copy Trace") && !selected_trace_id_.empty()) {
        const std::string text = format_trace_for_ai(store_, selected_trace_id_, options);
        ImGui::SetClipboardText(text.c_str());
        status_ = "Trace copied";
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy Node") && !selected_node_id_.empty()) {
        const std::string text = format_node_for_ai(store_, selected_node_id_, options);
        ImGui::SetClipboardText(text.c_str());
        status_ = "Node copied";
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy List")) {
        const std::string text = format_traces_list_for_ai(store_, 100, 0, options);
        ImGui::SetClipboardText(text.c_str());
        status_ = "Trace list copied";
    }
    ImGui::End();
}

void TraceViewerApp::draw() {
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y), ImGuiCond_FirstUseEver);

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

    ImGuiWindowFlags host_flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
    ImGui::Begin("Trace Viewer DockSpace", nullptr, host_flags);
    ImGui::PopStyleVar(2);

    ImGui::DockSpace(ImGui::GetID("TraceViewerDockSpace"), ImVec2(0, 0), ImGuiDockNodeFlags_PassthruCentralNode);

    if (ImGui::BeginMenuBar()) {
        ImGui::TextUnformatted("Trace Viewer");
        ImGui::EndMenuBar();
    }

    ImGui::End();

    draw_trace_list();
    draw_graph();
    draw_details();
    draw_export();
}

} // namespace trace_viewer
