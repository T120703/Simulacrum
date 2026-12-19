#include "consilium/voluntas/voluntas_types.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

using namespace simulacrum::consilium::voluntas;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}
} // namespace

int main() {
    IntentionKind kind = IntentionKind::Custom;
    require(std::string(intention_kind_name(IntentionKind::Action)) == "action", "kind name");
    require(parse_intention_kind("reply", kind) && kind == IntentionKind::Reply, "parse kind");
    require(!parse_intention_kind("invalid", kind), "reject invalid kind");

    IntentionStatus status = IntentionStatus::Pending;
    require(std::string(intention_status_name(IntentionStatus::WaitingChildren)) == "waiting_children",
            "status name");
    require(parse_intention_status("completed", status) && status == IntentionStatus::Completed,
            "parse status");
    require(!parse_intention_status("fulfilled", status), "reject legacy status name");

    GoalHorizon horizon = GoalHorizon::Session;
    require(std::string(goal_horizon_name(GoalHorizon::Persistent)) == "persistent", "horizon name");
    require(parse_goal_horizon("persistent", horizon) && horizon == GoalHorizon::Persistent,
            "parse horizon");

    WorkDirective directive = WorkDirective::None;
    require(std::string(work_directive_name(WorkDirective::Revise)) == "revise", "directive name");
    require(parse_work_directive("cancel", directive) && directive == WorkDirective::Cancel,
            "parse directive");

    require(is_open_status(IntentionStatus::Blocked) && is_open_status(IntentionStatus::WaitingChildren),
            "open statuses");
    require(!is_open_status(IntentionStatus::Completed) && !is_open_status(IntentionStatus::Cancelled),
            "closed statuses");
    require(is_schedulable_status(IntentionStatus::Pending) &&
            is_schedulable_status(IntentionStatus::Deferred), "schedulable statuses");
    require(!is_schedulable_status(IntentionStatus::WaitingChildren) &&
            !is_schedulable_status(IntentionStatus::Blocked), "non-schedulable statuses");
    require(is_closed_status(IntentionStatus::Completed) && is_closed_status(IntentionStatus::Cancelled),
            "closed status helper");

    AgendaItem item;
    item.id = 1;
    item.kind = IntentionKind::Action;
    item.horizon = GoalHorizon::Persistent;
    item.depends_on = {2, 3};
    item.payload = R"({"origin":"test"})";
    require(item.depends_on.size() == 2 && item.horizon == GoalHorizon::Persistent &&
            !item.payload.empty(), "unified AgendaItem fields");

    SelectResult selection;
    require(!selection.has_selection && selection.earliest_wake_ms == 0, "selection defaults");
    PruneOptions prune_options;
    require(prune_options.include_completed && prune_options.include_cancelled &&
            prune_options.keep_open_dependencies && prune_options.max_items == 0,
            "PruneOptions defaults");
    PruneResult prune_result;
    require(prune_result.pruned_items == 0 && prune_result.skipped_referenced == 0,
            "PruneResult defaults");

    UrgencyProfile base;
    require(base.weight == 1.0f && base.weights.urgency_weight == 1.0f &&
            base.weights.aging_cap == 0.5f && base.noise.amplitude == 0.0f,
            "UrgencyProfile defaults");
    UrgencyOverlay overlay;
    require(overlay.weight == 1.0f && overlay.urgency_weight_delta == 0.0f &&
            overlay.aging_cap_delta == 0.0f && overlay.noise_amplitude_delta == 0.0f,
            "UrgencyOverlay additive defaults");

    std::cout << "[PASS] consilium_voluntas_types_tests\n";
    return 0;
}
