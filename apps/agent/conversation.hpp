#pragma once
#include "history.hpp"
#include "memory_pipeline.hpp"
#include "consilium/behavior.hpp"
#include "consilium/consilium.hpp"
#include <functional>
#include <mutex>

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
    size_t episodes = 0, facts = 0, behaviors = 0;
};

class Conversation {
public:
    explicit Conversation(std::string storage = {});
    ~Conversation();
    Turn begin(const std::string& input, size_t budget);
    void acknowledge(const std::string& event, const std::string& text, bool complete);
    void clear();
    const memoria::MemoriaStore& memory() const { return store_; }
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

private:
    friend class ThinkingLoop;
    struct Evidence {
        std::vector<contextus::Entry> notes;
        memoria::GroundingStatus status = memoria::GroundingStatus::Empty;
        std::string reason = "no_evidence";
        std::string source_tier = "none"; // "history", "episode", "atomic", "none"
        size_t history_hits = 0, episode_hits = 0, atomic_hits = 0;
        double top_score = 0.0;
        bool has_oov = false;
    };
    Evidence recall_evidence(const std::string& input) const;
    std::vector<contextus::Entry> recall_notes(const std::string& input) const;
    std::vector<contextus::Entry> recall_interlocutor_notes() const;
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
    memoria::MemoriaStore store_;
    persona::Persona persona_;
    consilium::ConsiliumCoordinator coordinator_;
    std::shared_ptr<behavior::detail::Motivation> motivation_;
    std::unique_ptr<behavior::Session> behavior_;
    MemoryPipelineConfig memory_cfg_;
    MemoryRetrievalConfig retrieval_cfg_;
    MemoryRetentionConfig retention_cfg_;
    std::unique_ptr<MemoryLedger> ledger_;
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
