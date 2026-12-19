#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

using ActivationLogSink = std::function<void(const std::string&, const std::string&, const std::string&)>;

enum class RetrievalChannel : uint8_t { Mandatory = 0, Semantic, Association, ById };
enum class QueryCompileMode : uint8_t {
    KeywordOnly = 0, NaturalLanguage, InstructionDriven, InstructionPlusGraph,
    Default = InstructionPlusGraph, Exact = KeywordOnly, Semantic = NaturalLanguage
};
enum class RecallOperationKind : uint8_t { Recall = 0, Understand, Answer, Verify, Plan, Anticipate, Execute, Diagnose, Reflect, Associate };
enum class ActivationState : uint8_t { Fresh = 0, Stale, Released };
enum class MemoryItemState : uint8_t { Dormant = 0, Primed, Active, Fading };
enum class GroundingStatus : uint8_t { Grounded = 0, Empty, Insufficient, HypothesisOnly, ConflictDetected, MandatoryBlocked };

const char* recall_operation_kind_name(RecallOperationKind kind);
RecallOperationKind parse_recall_operation_kind(const std::string& text);
const char* grounding_status_name(GroundingStatus status);

struct MemoryActivationCandidate {
    std::string id;
    std::string content;
    double relevance{0.0};
    std::chrono::system_clock::time_point timestamp{};
    std::vector<std::string> tags;

    std::string template_id;
    std::string storage_group;
    std::string layer{"surface"};
    std::string scope{"topic"};
    std::string domain;
    std::string topic_id;
    std::string epistemic{"observation"};
    std::string lifecycle_status{"active"};
    std::string rendered_line;
    bool is_mandatory{false};
    bool blocks_action{false};
    std::vector<std::string> applies_to_actions;
    bool has_conflict{false};
    std::vector<std::string> conflict_ids;
    std::vector<std::string> anchor_sources;
    int graph_hop_depth{0};
    std::int64_t updated_at_ms{0};
    std::int32_t estimated_tokens{0};
};

struct RecallOperation {
    std::string intention;
    std::string query;
    std::vector<std::string> terms;
    std::size_t limit{5};
    RecallOperationKind kind{RecallOperationKind::Recall};
};
using RecallInstruction = RecallOperation;

struct MemoryActivationRequest {
    std::string frame_id;
    std::string intention;
    std::string query;
    std::vector<std::string> mandatory_ids;
    std::size_t limit{8};
    QueryCompileMode compile_mode{QueryCompileMode::Default};
    std::int64_t intention_id{0};
    std::optional<RecallOperationKind> operation;
    std::string tier{"chat"};
    std::string topic_id;
    std::string domain;
    std::string action_hint;
    std::vector<std::string> context_refs;
    std::vector<std::string> anchor_ids;
    int max_iterations{0};
    std::int64_t now_ms{0};
};

struct CompiledRetrievalPlan {
    MemoryActivationRequest request;
    RecallOperation recall;
    std::vector<std::string> mandatory_ids;
    std::vector<std::string> semantic_terms;
    std::string embedding_task_prefix;
    std::string compiled_query;
    std::vector<std::string> target_storage_groups;
    std::vector<std::string> preferred_kinds;
    std::vector<std::string> graph_relations;
    int max_graph_depth{2};
    std::size_t max_graph_nodes{32};
    double activation_threshold{0.65};
    std::size_t token_budget{1024};
    bool fetch_mandatory{true};
    bool use_graph{true};
    bool include_conflicts{true};
    bool validate_supersede{true};
};

struct ActivationWeights { double semantic{0.35}, contextual{0.20}, cognitive_demand{0.25}, association{0.15}, temporal{0.05}; };
struct TierContextBudget { std::size_t chat{1024}, planner{1536}, tool{512}; };
struct GroundingPolicyConfig {
    bool memory_first{true};
    bool allow_parametric_factual_answers{false};
    bool validate_memory_lifecycle{true};
    bool validate_conflicts{true};
    bool mandatory_instruction_loading{true};
    double min_identifier_coverage{0.50};
    double min_peak_separation{0.05};
};
struct MemoryActivationConfig {
    bool enabled{true};
    bool lazy_activation{true};
    bool instruction_driven{true};
    QueryCompileMode compile_mode{QueryCompileMode::InstructionPlusGraph};
    std::size_t max_results{8};
    double activation_threshold{0.65};
    double min_score{0.0};
    double min_semantic_gate{0.55};
    int max_recall_iterations{3};
    int max_graph_depth{2};
    std::size_t max_graph_nodes{32};
    bool refresh_on_resume{true};
    std::chrono::seconds freshness_ttl{300};
    ActivationWeights weights{};
    TierContextBudget context_budget{};
    GroundingPolicyConfig grounding{};
    double relative_dropoff_margin{0.09};
};
struct ActivationScoreBreakdown { double semantic{0}, contextual{0}, cognitive_demand{0}, association{0}, temporal{0}, total{0}; };
struct ActivatedMemory {
    MemoryActivationCandidate memory;
    double score{0};
    RetrievalChannel channel{RetrievalChannel::Semantic};
    MemoryItemState item_state{MemoryItemState::Active};
    ActivationScoreBreakdown breakdown{};
};
struct MemoryActivationFrame {
    std::string id;
    std::int64_t intention_id{0};
    std::string intention;
    std::string query;
    std::string action_hint;
    std::string tier{"chat"};
    RecallOperationKind operation{RecallOperationKind::Recall};
    std::vector<ActivatedMemory> memories;
    std::vector<ActivatedMemory> primed_memories;
    std::vector<std::string> mandatory_ids;
    std::vector<std::string> anchor_ids;
    std::unordered_map<std::string, std::int64_t> version_stamps;
    std::chrono::system_clock::time_point created_at{};
    ActivationState state{ActivationState::Fresh};
    std::uint64_t generation{0};
    std::size_t token_budget{1024};
    std::size_t tokens_used{0};
    int iterations_used{0};
    double top_semantic_score{0.0};
    double background_median_score{0.0};
    double peak_separation{0.0};
    std::string render() const;
};
struct GroundingAssessment {
    bool valid{true};
    std::string reason;
    std::vector<std::string> unsupported_claims;
    GroundingStatus status{GroundingStatus::Empty};
    bool can_answer_factually{false};
    bool must_state_unknown{true};
    bool has_unresolved_conflict{false};
    bool has_hypothesis_only{false};
    bool blocked_by_instruction{false};
    bool needs_additional_recall{false};
    std::vector<std::string> verified_memory_ids;
    std::vector<std::string> hypothesis_memory_ids;
    std::vector<std::string> conflict_memory_ids;
    std::vector<std::string> mandatory_memory_ids;
    std::vector<std::string> blocking_reasons;
};
struct RetrievalPolicy { std::size_t max_results{5}; double min_score{0.0}; double recency_weight{0.0}; };

class IMemoryActivationBackend {
public:
    using Ptr = std::shared_ptr<IMemoryActivationBackend>;
    virtual ~IMemoryActivationBackend() = default;
    virtual bool is_available() const { return true; }
    virtual std::vector<MemoryActivationCandidate> fetch_mandatory(const CompiledRetrievalPlan&);
    virtual std::vector<MemoryActivationCandidate> search_semantic(const CompiledRetrievalPlan&, const std::string& query_override = "");
    virtual std::vector<MemoryActivationCandidate> traverse_associations(const CompiledRetrievalPlan&, const std::vector<std::string>& anchor_ids);
    virtual std::vector<MemoryActivationCandidate> fetch_by_ids(const std::vector<std::string>&);
    virtual std::vector<MemoryActivationCandidate> retrieve(const RecallOperation&, const RetrievalPolicy&);
};

class RecallInstructionCompiler {
public:
    explicit RecallInstructionCompiler(MemoryActivationConfig cfg = {});
    void configure(const MemoryActivationConfig& cfg);
    std::optional<RecallOperation> compile(const std::string&, const std::string&, std::size_t limit = 5) const;
    CompiledRetrievalPlan compile(const MemoryActivationRequest&) const;
    static std::string normalize_keywords(const std::string& raw);
    static std::string task_prefix_for(RecallOperationKind kind);
private:
    MemoryActivationConfig cfg_;
};
class ActivationScorer {
public:
    ActivationScoreBreakdown score_breakdown(const MemoryActivationCandidate&, const CompiledRetrievalPlan&, const MemoryActivationConfig&, std::chrono::system_clock::time_point now = std::chrono::system_clock::now()) const noexcept;
    double score(const MemoryActivationCandidate&, const MemoryActivationConfig&, std::chrono::system_clock::time_point now = std::chrono::system_clock::now()) const noexcept;
    double score(const MemoryActivationCandidate&, const RetrievalPolicy&, std::chrono::system_clock::time_point now = std::chrono::system_clock::now()) const noexcept;
    static bool is_active_lifecycle(const std::string& lifecycle_status);
    static std::int32_t estimate_tokens(const std::string& text);
};
class GroundingValidator {
public:
    explicit GroundingValidator(GroundingPolicyConfig cfg = {});
    void configure(const GroundingPolicyConfig& cfg);
    GroundingAssessment evaluate(const MemoryActivationFrame&, const std::string& action_hint = "") const;
    GroundingAssessment validate(const MemoryActivationFrame&, const std::string& response) const;
private:
    GroundingPolicyConfig cfg_;
};
class MemoryActivationEngine {
public:
    MemoryActivationEngine() = default;
    explicit MemoryActivationEngine(IMemoryActivationBackend&);
    MemoryActivationEngine(MemoryActivationConfig, IMemoryActivationBackend&);
    MemoryActivationEngine(MemoryActivationConfig, IMemoryActivationBackend::Ptr, ActivationLogSink = nullptr);
    void configure(const MemoryActivationConfig&, IMemoryActivationBackend::Ptr = nullptr, ActivationLogSink = nullptr);
    void set_backend(IMemoryActivationBackend::Ptr);
    const MemoryActivationConfig& config() const noexcept { return config_; }
    bool has_backend() const noexcept;
    MemoryActivationFrame activate(const MemoryActivationRequest&);
    MemoryActivationFrame activate(const std::string&, const std::string&, const RetrievalPolicy& = {});
    MemoryActivationFrame ensure_fresh_frame(const MemoryActivationRequest&);
    std::optional<MemoryActivationFrame> get_frame(const std::string&) const;
    std::optional<MemoryActivationFrame> get_frame_for_intention(std::int64_t) const;
    void mark_memory_changed(const std::string&);
    void mark_all_stale();
    void release_frame(const std::string&);
    void release_intention_frame(std::int64_t);
    std::string render_active_context(const std::string&) const;
    void clear();
    const std::optional<MemoryActivationFrame>& current_frame() const noexcept { return last_frame_; }
    static std::string frame_key_for_intention(std::int64_t);
private:
    IMemoryActivationBackend* active_backend() const noexcept;
    std::string resolve_frame_id(const MemoryActivationRequest&) const;
    bool validate_frame_versions_locked(const MemoryActivationFrame&) const;
    void emit_log(const std::string&, const std::string& = "") const;
    MemoryActivationConfig config_{};
    IMemoryActivationBackend* raw_backend_{nullptr};
    IMemoryActivationBackend::Ptr owned_backend_;
    ActivationLogSink log_sink_;
    mutable std::mutex mtx_;
    std::unordered_map<std::string, MemoryActivationFrame> frames_;
    std::optional<MemoryActivationFrame> last_frame_;
};

using MemoryCandidate = MemoryActivationCandidate;
using ActivationFrame = MemoryActivationFrame;
using GroundingResult = GroundingAssessment;

} // namespace simulacrum::cognitive
