#pragma once

#include "trace_viewer/viewer_store.hpp"

#include <string>

struct GLFWwindow;

namespace trace_viewer {

class TraceViewerApp {
public:
    TraceViewerApp(GLFWwindow* window, std::string database_path);
    void draw();

private:
    GLFWwindow* window_;
    std::string database_path_;
    ViewerStore store_;
    std::string selected_trace_id_;
    std::string selected_node_id_;
    std::string status_;
    bool show_demo_ = false;

    void draw_trace_list();
    void draw_graph();
    void draw_details();
    void draw_export();
};

} // namespace trace_viewer
