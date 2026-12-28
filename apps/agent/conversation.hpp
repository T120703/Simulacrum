#pragma once
#include "history.hpp"
#include "consilium/behavior.hpp"
#include "consilium/consilium.hpp"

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

class Conversation {
public:
    explicit Conversation(std::string storage = {});
    Turn begin(const std::string& input, size_t budget);
    void acknowledge(const std::string& event, const std::string& text, bool complete);
    void clear();
    const memoria::MemoriaStore& memory() const { return store_; }
    const std::string& runtime() const { return runtime_; }
    std::optional<behavior::Phase> delivered() const { return delivered_; }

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
    void refresh_objects();
    void save(const Pending&, const std::string&);
};
}
