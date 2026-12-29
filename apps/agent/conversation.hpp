#pragma once
#include "history.hpp"
#include "consilium/behavior.hpp"
#include "consilium/consilium.hpp"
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
    Turn begin(const std::string& input, size_t budget);
    void acknowledge(const std::string& event, const std::string& text, bool complete);
    void clear();
    const memoria::MemoriaStore& memory() const { return store_; }
    const std::string& runtime() const { return runtime_; }
    std::optional<behavior::Phase> delivered() const { return delivered_; }
    uint64_t ui_revision() const;
    CognitiveSnapshot cognitive_snapshot() const;

private:
    friend class ThinkingLoop;
    std::vector<contextus::Entry> recall_notes(const std::string& input) const;
    struct Pending {
        std::string event, input, note;
        consilium::voluntas::IntentionId task;
        behavior::Plan plan;
    };
    memoria::Json settings_, dimensions_, traits_;
    std::string storage_, runtime_, session_;
    std::shared_ptr<void> storage_lock_;
    memoria::MemoriaStore store_;
    persona::Persona persona_;
    consilium::ConsiliumCoordinator coordinator_;
    std::shared_ptr<behavior::detail::Motivation> motivation_;
    std::unique_ptr<behavior::Session> behavior_;
    History history_;
    std::string previous_intent_;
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
