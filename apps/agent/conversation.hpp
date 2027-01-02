#pragma once
#include "agent_roles.hpp"
#include "history.hpp"
#include "memory_pipeline.hpp"
#include "memory_retriever.hpp"
#include "note_store.hpp"
#include "utterance.hpp"
#include "consilium/behavior.hpp"
#include "consilium/consilium.hpp"
#include <functional>
#include <mutex>
#include <unordered_map>

namespace simulacrum::consilium::behavior::detail { class Motivation; }

namespace simulacrum::agent {
namespace behavior = consilium::behavior;
struct Turn {
    std::string event;
    uint64_t revision = 0;
    machina::ChatInput speaker;
    contextus::Assembly thinking;
    std::vector<std::string> intents;
    bool stimulated = false;
    std::string role_profile;
    UtteranceFrame utterance;
    std::vector<std::string> evidence_ids;
};

struct ObjectSummary {
    std::string id;
    double score = 0, salience = 0, habituation = 0;
    bool question = false, has_desire = false, has_peer = false, blocked = false, dormant = false;
    bool curiosity_done = false, social_done = false;
};

struct CognitiveSnapshot {
    uint64_t revision = 0;
    std::string profile_id;
    double vigilance = 0, positive = 0, negative = 0;
    double curiosity_emotion = 0;
    std::string top_emotion;
    double curiosity = 0, social = 0, rest = 0;
    bool postpone = false, affect_rest = false;
    size_t object_total = 0, object_blocked = 0, object_dormant = 0;
    std::vector<ObjectSummary> ranked_objects;
    std::string last_intent, last_expression, last_delivery;
    size_t episodes = 0, facts = 0, notes = 0, behaviors = 0;
};

class Conversation {
public:
    explicit Conversation(std::string storage = {});
    ~Conversation();
    Turn begin(const std::string& input, size_t budget);
    void acknowledge(const std::string& event, const std::string& text, bool complete);
    void clear();
    const memoria::MemoriaStore& memory() const { return store_; }
    memoria::MemoriaStore& memory_mut() { return store_; }
    NoteStore& notes() { return *notes_; }
    const NoteStore& notes() const { return *notes_; }
    bool has_any_notes() const { return notes_ && notes_->count() > 0; }
    const std::string& runtime() const { return runtime_; }
    std::optional<behavior::Phase> delivered() const { return delivered_; }
    struct RetentionPruneResult {
        size_t history_pruned = 0;
        size_t episodes_archived = 0;
    };
    uint64_t ui_revision() const;
    CognitiveSnapshot cognitive_snapshot() const;
    std::vector<ConsiliumHistoryEntry> session_history(bool include_private = true) const;
    std::vector<ConsiliumHistoryMatch> query_session_history(const HistoryQuery& query) const;
    RetentionPruneResult enforce_retention(int64_t now_ms_override = 0);
    const MemoryRetentionConfig& retention_config() const { return retention_cfg_; }
    void set_context_length(size_t context_length) { context_length_ = context_length; }
    size_t context_length() const { return context_length_; }
    void set_parallel_workers(bool enabled) { parallel_workers_ = enabled; }
    bool parallel_workers_supported() const { return parallel_workers_; }
    const AgentRolesConfig& roles_config() const { return roles_cfg_; }
    const UtteranceConfig& utterance_config() const { return utterance_cfg_; }
    std::string active_role_profile_name(size_t budget = 0) const;
    const RoleProfileConfig& active_role_profile(size_t budget = 0) const;
    struct WorkerRouteDetail {
        std::string worker;
        float score = 0.0f;
        float step_score = 0.0f;
        float goal_score = 0.0f;
        std::string source; // "structural" | "intentio_step" | "intentio_goal_attention" | "fallback"
    };
    WorkerRouteDetail route_worker_with_attention(const std::string& text,
                                                  const std::string& task_goal,
                                                  const std::vector<std::string>& allowed_workers = {},
                                                  const std::string& fallback = "analysis");
    std::string route_worker_by_intentio(const std::string& text,
                                         const std::vector<std::string>& allowed_workers = {},
                                         const std::string& fallback = "analysis",
                                         const std::string& task_goal = "");
    std::vector<std::string> narrow_worker_tools_by_intentio(const std::string& worker_type,
                                                             const std::string& brief,
                                                             const std::vector<std::string>& step_tools);
    bool embedding_enabled() const { return memory_embedder_ != nullptr; }

private:
    friend class ThinkingLoop;
    friend class Orchestrator;
    using Evidence = EvidenceBundle;
    MemoryRetriever make_retriever() const;
    Evidence recall_evidence(const std::string& input, const RoleProfileConfig* role_profile = nullptr) const;
    std::vector<contextus::Entry> recall_notes(const std::string& input) const;
    std::vector<contextus::Entry> recall_interlocutor_notes() const;
    std::vector<RetrievalHit> worker_search_memory(const std::string& tier,
                                                   const std::string& query,
                                                   size_t max_hits = 4) const;
    std::optional<std::pair<std::string, std::string>> worker_read_excerpt(
        const std::string& ref_id,
        const std::string& focus,
        size_t max_excerpt_chars) const;
    std::vector<RetrievalHit> worker_traverse_links(const std::string& ref_id,
                                                    uint32_t max_hops = 1) const;
    bool has_any_memory() const;
    std::string persona_identity_context() const;
    void set_memory_wake(std::function<void()> wake);
    void notify_memory_work();
    void record_consilium_history(ConsiliumHistoryEntry entry);
    struct Pending {
        std::string event, input, note;
        consilium::voluntas::IntentionId task;
        behavior::Plan plan;
        std::string grounding_mode;
        bool allow_tools = true;
        bool ask_gap = false;
        bool ask_identity = false;
        bool classify_identity_answer = false;
        std::string answering;
        std::string answering_event;
        bool learned = false;
        bool learned_identity = false;
        bool uncertain_hit = false;
        std::string goal_summary;
        std::vector<std::string> intents;
        std::string route = "direct";
        memoria::Json consilium_context = memoria::Json::object();
    };
    memoria::Json settings_, dimensions_, traits_;
    std::string storage_, runtime_, session_;
    std::shared_ptr<void> storage_lock_;
    std::shared_ptr<memoria::EmbeddingAdapter> memory_embedder_;
    std::shared_ptr<consilium::intentio::EmbeddingAdapter> intent_embedder_;
    memoria::MemoriaStore store_;
    persona::Persona persona_;
    consilium::ConsiliumCoordinator coordinator_;
    std::shared_ptr<behavior::detail::Motivation> motivation_;
    std::unique_ptr<behavior::Session> behavior_;
    MemoryPipelineConfig memory_cfg_;
    MemoryRetrievalConfig retrieval_cfg_;
    MemoryRetentionConfig retention_cfg_;
    AgentRolesConfig roles_cfg_ = AgentRolesConfig::defaults();
    UtteranceConfig utterance_cfg_ = UtteranceConfig::defaults();
    UtteranceAnalyzer utterance_{UtteranceConfig::defaults()};
    size_t context_length_ = 0;
    bool parallel_workers_ = false;
    std::unique_ptr<MemoryLedger> ledger_;
    std::unique_ptr<NoteStore> notes_;
    mutable std::mutex wake_mutex_;
    std::function<void()> memory_wake_;
    History history_;
    std::string previous_intent_, open_question_, open_question_event_, open_identity_event_;
    bool open_identity_gap_ = false;
    bool greeted_in_session_ = false;
    std::optional<Pending> pending_;
    std::optional<behavior::Phase> delivered_;
    uint64_t turn_ = 0;
    uint64_t revision_ = 0;
    mutable std::mutex ui_mutex_;
    std::string last_intent_ = "-", last_expression_ = "-", last_delivery_ = "-";
    uint64_t ui_epoch_ = 1;
    void refresh_objects();
    void save(const Pending&, const std::string&);
};
}
