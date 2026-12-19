#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace simulacrum::agent {

enum class LogTag {
    System,
    UserInput,
    Intent,
    Focus,
    Persona,
    Emotion,
    MemoryL1,
    MemoryL2,
    Context,
    LlmChat,
    Consolidate,
    Error
};

const char* log_tag_name(LogTag tag);

enum class CognitiveDepth {
    None,
    Chat,
    ReasoningPlanner,
    WorkerTool
};

const char* cognitive_depth_name(CognitiveDepth depth);

struct DebugLoggerConfig {
    bool        enabled               = false;
    std::string log_file              = "logs/agent_debug.log";
    bool        split_long_logs       = false;
    std::string artifact_dir          = "logs/artifacts";
    std::string graph_db              = "logs/trace_graph.sqlite";
    bool        log_full_prompt       = true;
    bool        log_llm_reasoning     = true;
    bool        log_consolidation_raw = true;
    size_t      ring_buffer_size      = 100;
};

struct TraceItemRef {
    std::string ref_kind; // "memory" | "episode" | "topic" | "goal" | "turn"
    std::string ref_id;
    std::string role;
    float       score = 0.0f;
};

struct TraceNodeInput {
    LogTag                    tag               = LogTag::System;
    CognitiveDepth            depth             = CognitiveDepth::None; // None -> pakai scope thread_local
    std::string               node_kind         = "event";
    std::string               summary;
    std::string               artifact_category;  // "" | "prompts" | "contexts" | "selections" | "consolidations"
    std::string               artifact_payload;   // teks atau JSON string
    bool                      payload_is_json   = false;
    std::vector<std::string>  parent_nodes;       // kosong -> pakai active parent di thread_local
    std::string               edge_rel          = "next";
    std::string               route;
    std::string               intent_tag;
    std::string               emotion_tag;
    std::string               topic_id;
    int64_t                   token_count       = 0;
    double                    duration_ms       = 0.0;
    std::string               attrs_json        = "{}";
    std::vector<TraceItemRef> item_refs;
};

struct TraceNodeRecord {
    std::string node_id;
    std::string trace_id;
    int         seq_in_trace = 0;
    int64_t     ts_ms        = 0;
    std::string tag;
    std::string cognitive_depth;
    std::string node_kind;
    std::string summary;
    std::string route;
    std::string intent_tag;
    std::string emotion_tag;
    std::string topic_id;
    int64_t     token_count  = 0;
    double      duration_ms  = 0.0;
    std::string attrs_json;
    std::string artifact_id;
    std::string artifact_cat;
    std::string artifact_file;
    int64_t     artifact_off = 0;
    int64_t     artifact_len = 0;
};

struct TraceEdgeRecord {
    int64_t     edge_id = 0;
    std::string trace_id;
    std::string from_node;
    std::string to_node;
    std::string rel;
    std::string label;
    int64_t     ts_ms = 0;
};

class AgentDebugLogger {
public:
    class ScopedTrace {
    public:
        ScopedTrace(AgentDebugLogger* logger,
                    std::string trace_id,
                    std::string default_parent_node = "",
                    CognitiveDepth default_depth = CognitiveDepth::None);
        ScopedTrace(AgentDebugLogger* logger, const std::string& kind,
                    const std::string& session, CognitiveDepth depth, const std::string& label);
        ~ScopedTrace();
        std::string status = "ok";

        ScopedTrace(const ScopedTrace&) = delete;
        ScopedTrace& operator=(const ScopedTrace&) = delete;

        void set_parent(const std::string& node_id);
        void set_depth(CognitiveDepth depth);
        const std::string& trace_id() const noexcept { return trace_id_; }

    private:
        AgentDebugLogger* logger_ = nullptr;
        std::string       trace_id_;
        std::string       prev_trace_id_;
        std::string       prev_parent_node_;
        CognitiveDepth    prev_depth_ = CognitiveDepth::None;
        bool              owns_trace_ = false;
        bool              active_     = false;
    };

    AgentDebugLogger() = default;
    ~AgentDebugLogger();

    AgentDebugLogger(const AgentDebugLogger&) = delete;
    AgentDebugLogger& operator=(const AgentDebugLogger&) = delete;

    bool configure(const DebugLoggerConfig& cfg);
    void close();

    void set_enabled(bool v);
    bool enabled() const;
    const DebugLoggerConfig& config() const { return cfg_; }

    // API trace graph
    std::string begin_trace(const std::string& trace_kind,
                            const std::string& session_id,
                            CognitiveDepth depth,
                            const std::string& label);
    void update_trace_depth(const std::string& trace_id, CognitiveDepth depth);
    void end_trace(const std::string& trace_id,
                   const std::string& status = "ok",
                   CognitiveDepth final_depth = CognitiveDepth::None);

    // Mengembalikan node_id yang baru dibuat (kosong jika logger nonaktif)
    std::string log_node(const TraceNodeInput& in, const std::string& explicit_trace_id = "");
    void        link_nodes(const std::string& trace_id,
                           const std::string& from_node,
                           const std::string& to_node,
                           const std::string& rel,
                           const std::string& label = "");

    // API lama tetap dipertahankan (otomatis ikut split & masuk graph bila split_long_logs=true)
    void log(LogTag tag, const std::string& summary, const std::string& detail_block = "");

    // API baca/filter untuk aplikasi viewer & unit test
    std::vector<TraceNodeRecord> query_nodes(int64_t from_ms = 0,
                                             int64_t to_ms = 0,
                                             const std::string& depth = "",
                                             const std::string& tag = "",
                                             size_t limit = 100) const;
    std::vector<TraceEdgeRecord> query_edges(const std::string& trace_id) const;
    std::string                  read_artifact(const std::string& artifact_file,
                                               int64_t offset,
                                               int64_t length) const;

    std::vector<std::string> recent_entries(size_t max_count = 20) const;
    void clear_ring_buffer();

    static std::string current_trace_id();
    static std::string current_parent_node();
    static CognitiveDepth current_depth();

private:
    static std::string format_timestamp_now();
    static int64_t     now_epoch_ms();
    static std::string default_artifact_category(LogTag tag, const std::string& summary);

    bool open_outputs_locked();
    void close_outputs_locked();
    bool open_graph_db_locked();
    std::string next_id_locked(const char* counter_name, char prefix);
    bool write_artifact_locked(const std::string& category,
                               const std::string& artifact_id,
                               const std::string& trace_id,
                               const std::string& node_id,
                               CognitiveDepth depth,
                               int64_t ts_ms,
                               const std::string& payload,
                               bool payload_is_json,
                               std::string& file_out,
                               int64_t& offset_out,
                               int64_t& len_out);
    void append_main_log_locked(const std::string& line);
    std::string ensure_fallback_trace_locked(CognitiveDepth depth, int64_t ts_ms);

    struct ArtifactStream {
        std::ofstream stream;
        std::string   rel_file;
    };

    mutable std::mutex                             mutex_;
    DebugLoggerConfig                              cfg_;
    std::ofstream                                  file_;
    std::deque<std::string>                        ring_;
    sqlite3*                                       db_ = nullptr;
    std::unordered_map<std::string, ArtifactStream> artifact_streams_;
    std::unordered_map<std::string, int>           trace_seq_map_;
    uint64_t                                       trace_seq_    = 0;
    uint64_t                                       node_seq_     = 0;
    uint64_t                                       artifact_seq_ = 0;
    std::unordered_map<CognitiveDepth, std::string> background_traces_;
};

} // namespace simulacrum::agent
