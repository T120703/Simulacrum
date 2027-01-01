#pragma once
#include "consilium/voluntas/agenda_store.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
namespace simulacrum::consilium::voluntas {
class IVoluntasEngine {
public:
 virtual ~IVoluntasEngine() = default;
 virtual IntentionId add(AgendaItem) = 0;
 virtual std::vector<IntentionId> add_batch(std::vector<AgendaBatchEntry>) = 0;
 virtual bool update(const AgendaItem&) = 0;
 virtual bool set_status(IntentionId, IntentionStatus, int64_t now_ms=0) = 0;
 virtual std::optional<AgendaItem> get(IntentionId) const = 0;
 virtual std::vector<AgendaItem> list(const AgendaFilter& = {}) const = 0;
 virtual SelectResult select_next(int64_t, const std::string& session_id="") = 0;
 virtual DirectiveResult apply_directive(const DirectiveRequest&) = 0;
 virtual size_t wake_knowledge_gap(const std::string&, int64_t now_ms=0) = 0;
 virtual AgendaSnapshot snapshot(int64_t now_ms=0, const std::string& session_id="") const = 0;
 virtual std::vector<WorkRevision> list_revisions(IntentionId item_id=0) const = 0;
 virtual PruneResult prune_closed(const PruneOptions& = {}) = 0;
 virtual void clear() = 0;
 virtual void set_base_urgency_profile(UrgencyProfile) = 0;
 virtual void set_urgency_overlay(const std::string&, UrgencyOverlay) = 0;
 virtual bool remove_urgency_overlay(const std::string&) = 0;
 virtual void clear_urgency_overlays() = 0;
 virtual UrgencyProfile effective_urgency_profile() const = 0;
 virtual std::string last_error() const { return {}; }
};
class VoluntasEngine final : public IVoluntasEngine {
public:
 explicit VoluntasEngine(std::shared_ptr<IAgendaStore>);

 IntentionId add(AgendaItem) override;
 std::vector<IntentionId> add_batch(std::vector<AgendaBatchEntry>) override;
 bool update(const AgendaItem&) override;
 bool set_status(IntentionId, IntentionStatus, int64_t=0) override;
 std::optional<AgendaItem> get(IntentionId) const override;
 std::vector<AgendaItem> list(const AgendaFilter& = {}) const override;
 SelectResult select_next(int64_t, const std::string& = "") override;
 DirectiveResult apply_directive(const DirectiveRequest&) override;
 size_t wake_knowledge_gap(const std::string&, int64_t=0) override;
 AgendaSnapshot snapshot(int64_t=0, const std::string& = "") const override;
 std::vector<WorkRevision> list_revisions(IntentionId=0) const override;
 PruneResult prune_closed(const PruneOptions& = {}) override;
 void clear() override;
 void set_base_urgency_profile(UrgencyProfile) override;
 void set_urgency_overlay(const std::string&, UrgencyOverlay) override;
 bool remove_urgency_overlay(const std::string&) override;
 void clear_urgency_overlays() override;
 UrgencyProfile effective_urgency_profile() const override;
 std::string last_error() const override { return store_ ? store_->last_error() : std::string{}; }
private:
 bool transition(AgendaItem, IntentionStatus, int64_t, const std::string& session);
 mutable std::recursive_mutex mutex_;
 std::shared_ptr<IAgendaStore> store_;
 UrgencyProfile base_;
 std::map<std::string,UrgencyOverlay> overlays_;
};
}
