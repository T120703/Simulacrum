#pragma once

#include "cognitive/runtime/cognitive_core.hpp"
#include "intent-recognizer/intent_recognizer.hpp"

#include <memory>
#include <string>

namespace simulacrum::agent {

class Tier1CallStreamFilter {
public:
    explicit Tier1CallStreamFilter(bool allow_escape = true);
    std::string feed(const std::string& piece);
    std::string finish();
    bool should_abort() const noexcept { return should_abort_; }
    bool has_captured_call() const noexcept;
    std::string captured_call() const;
    std::string visible_text() const;
    static std::string strip_directives(const std::string& raw);

private:
    enum class State { Normal, MaybeMarker, CapturingCall };
    bool is_complete_marker(const std::string& buf) const;
    bool is_prefix_of_marker(const std::string& buf) const;
    bool allow_escape_ = true;
    State state_ = State::Normal;
    bool marker_boundary_ = true;
    bool should_abort_ = false;
    std::string marker_buf_;
    std::string call_buf_;
    std::string visible_buf_;
};

class ToolArgResolver {
public:
    ToolArgResolver() = default;
    explicit ToolArgResolver(std::shared_ptr<intent::IntentRecognizer> recognizer,
                             std::string workspace_root = ".", bool memory_enabled = false,
                             float min_confidence = 0.42f);

    void configure(std::shared_ptr<intent::IntentRecognizer> recognizer,
                   std::string workspace_root, bool memory_enabled, float min_confidence = 0.42f);
    bool has_recognizer() const noexcept { return static_cast<bool>(recognizer_); }
    cognitive::ResolvedToolIntent resolve(const std::string& intent_text,
                                          const std::string& origin_tier) const;

    static bool extract_file_read_args(const std::string&, const std::string&, std::string&, std::string&);
    static bool extract_dir_list_args(const std::string&, const std::string&, std::string&, std::string&);
    static bool extract_grep_args(const std::string&, const std::string&, std::string&, std::string&);
    static bool extract_memory_recall_args(const std::string&, std::string&, std::string&);
    static bool extract_memory_note_args(const std::string&, std::string&, std::string&);

private:
    cognitive::ResolvedToolIntent resolve_explicit_call(const std::string& query_text,
                                                         const std::string& origin) const;
    std::shared_ptr<intent::IntentRecognizer> recognizer_;
    std::string workspace_root_ = ".";
    bool memory_enabled_ = false;
    float min_confidence_ = 0.42f;
};

} // namespace simulacrum::agent
