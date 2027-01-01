#include "consilium/voluntas/session_visibility.hpp"
#include "consilium/coordinator/consilium_coordinator.hpp"
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <nlohmann/json.hpp>

namespace simulacrum::consilium {
namespace {
voluntas::IntentionId positive_id(const std::string& text) {
    voluntas::IntentionId value = 0;
    if (text.empty()) return 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size() && value > 0 ? value : 0;
}
voluntas::IntentionKind agenda_kind(intentio::EmittedKind kind) {
    switch (kind) {
        case intentio::EmittedKind::Reply: return voluntas::IntentionKind::Reply;
        case intentio::EmittedKind::Goal: return voluntas::IntentionKind::Goal;
        case intentio::EmittedKind::Action: return voluntas::IntentionKind::Action;
        case intentio::EmittedKind::Maintenance: return voluntas::IntentionKind::Maintenance;
        case intentio::EmittedKind::Custom: return voluntas::IntentionKind::Custom;
        case intentio::EmittedKind::Directive: break;
    }
    throw std::invalid_argument("directive is not an agenda item");
}
bool parent_visible(const voluntas::IVoluntasEngine& engine, voluntas::IntentionId id,
                  const std::string& session) {
    auto item = engine.get(id);
    return item && voluntas::detail::session_visible(*item,session);
}
voluntas::AgendaItem make_agenda(const intentio::EmittedIntention& emitted, const TurnInput& input) {
    voluntas::AgendaItem agenda;
    agenda.kind = agenda_kind(emitted.kind);
    agenda.session_id = input.session_id;
    agenda.topic_id = emitted.topic_id;
    agenda.summary = emitted.summary;
    agenda.batch_correlation_id = input.correlation_id;
    agenda.external_emitted_id = emitted.emitted_id;
    agenda.sequence_order = emitted.sequence_order;
    agenda.urgency = emitted.urgency;
    agenda.importance = emitted.importance;
    agenda.social_expectation = emitted.social_expectation;
    agenda.created_at_ms = input.now_ms;
    agenda.updated_at_ms = input.now_ms;
    if (!emitted.target.empty() || !emitted.params.empty() || !emitted.metadata.empty()) {
        agenda.payload = nlohmann::json{{"target", emitted.target},
                                        {"params", emitted.params},
                                        {"metadata", emitted.metadata}}.dump();
    }
    return agenda;
}
void dispatch(const TurnInput& input, TurnOutcome& out, voluntas::IVoluntasEngine& engine) {
    const auto& items = out.intentio_result.emission.intentions;
    const auto n = items.size();
    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0; i < n; ++i) {
        if (!items[i].emitted_id.empty()) index.emplace(items[i].emitted_id, i);
    }
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const bool left=items[a].kind==intentio::EmittedKind::Directive;
        const bool right=items[b].kind==intentio::EmittedKind::Directive;
        if(left!=right)return left;
        return items[a].sequence_order < items[b].sequence_order;
    });
    // 0 = unvisited, 1 = dispatched, 2 = failed. Errors propagate to descendants.
    std::vector<int> status(n, 0);
    std::vector<voluntas::IntentionId> registered(n, 0);
    size_t remaining = n;
    auto fail = [&](size_t i, const std::string& reason) {
        out.dispatch_errors.push_back({items[i].emitted_id, reason});
        status[i] = 2;
        --remaining;
    };
    while (remaining) {
        bool advanced = false;
        for (auto i : order) {
            if (status[i]) continue;
            const auto& emitted = items[i];
            std::vector<std::string> refs = emitted.depends_on;
            if (!emitted.parent_emitted_id.empty()) refs.push_back(emitted.parent_emitted_id);
            bool waiting = false;
            std::string reason;
            for (const auto& ref : refs) {
                auto found = index.find(ref);
                if (found == index.end()) { reason = "unresolved emitted reference: " + ref; break; }
                if (status[found->second] == 2) { reason = "prerequisite failed: " + ref; break; }
                if (status[found->second] == 0) waiting = true;
            }
            if (!reason.empty()) { fail(i, reason); advanced = true; continue; }
            if (waiting) continue;
            if (emitted.kind == intentio::EmittedKind::Directive) {
                voluntas::DirectiveRequest request;
                if (!voluntas::parse_work_directive(emitted.directive, request.directive) ||
                    request.directive == voluntas::WorkDirective::None) {
                    fail(i, "invalid directive: " + emitted.directive); advanced = true; continue;
                }
                request.target_id = positive_id(emitted.target_ref);
                if (!emitted.target_ref.empty() && !request.target_id) {
                    fail(i, "unresolved directive target: " + emitted.target_ref); advanced = true; continue;
                }
                request.session_id = input.session_id;
                request.note = emitted.summary;
                request.now_ms = input.now_ms;
                out.directive_results.push_back(engine.apply_directive(request));
                status[i] = 1; --remaining; advanced = true;
                continue;
            }
            auto agenda = make_agenda(emitted, input);
            if (!emitted.parent_emitted_id.empty()) {
                agenda.parent_id = registered[index.at(emitted.parent_emitted_id)];
                if (!agenda.parent_id) reason = "parent not registered: " + emitted.parent_emitted_id;
            } else if (!emitted.target_ref.empty()) {
                agenda.parent_id = positive_id(emitted.target_ref);
                if (!agenda.parent_id || !parent_visible(engine, agenda.parent_id, input.session_id))
                    reason = "unresolved or cross-session parent: " + emitted.target_ref;
            } else {
                agenda.parent_id = input.parent_id;
                if (agenda.parent_id && !parent_visible(engine, agenda.parent_id, input.session_id))
                    reason = "unresolved or cross-session input parent";
            }
            for (const auto& ref : emitted.depends_on) {
                auto id = registered[index.at(ref)];
                if (!id) reason = "dependency not registered: " + ref;
                else agenda.depends_on.push_back(id);
            }
            if (!reason.empty()) { fail(i, reason); advanced = true; continue; }
            const auto dependencies = agenda.depends_on;
            try {
                auto id = engine.add(std::move(agenda));
                if (id <= 0) {
                    const auto err = engine.last_error();
                    fail(i, err.empty() ? "agenda registration failed" : ("agenda registration failed: " + err));
                    advanced = true;
                    continue;
                }
                registered[i] = id;
                out.dispatched_intentions.push_back({emitted.emitted_id, id, emitted.kind,
                                                     emitted.sequence_order, dependencies});
                status[i] = 1; --remaining; advanced = true;
            } catch (const std::exception& error) {
                fail(i, std::string("agenda registration failed: ") + error.what());
                advanced = true;
            }
        }
        if (!advanced) {
            for (auto i : order) if (!status[i]) fail(i, "cycle in emitted references");
        }
    }
}
} // namespace
ConsiliumCoordinator::ConsiliumCoordinator(std::shared_ptr<intentio::IntentPipeline> pipeline,
    std::shared_ptr<voluntas::IVoluntasEngine> engine)
    : pipeline_(std::move(pipeline)), voluntas_(engine ? std::move(engine) :
        std::make_shared<voluntas::VoluntasEngine>(std::make_shared<voluntas::InMemoryAgendaStore>())) {
    if (!pipeline_) throw std::invalid_argument("IntentPipeline must not be null");
}
ConsiliumCoordinator ConsiliumCoordinator::persistent(
        std::shared_ptr<intentio::IntentPipeline> pipeline, const std::string& storage_dir) {
    if (!pipeline || storage_dir.empty())
        throw std::invalid_argument("persistent coordinator needs pipeline and storage_dir");
    const auto directory = std::filesystem::path(storage_dir) / "voluntas";
    std::filesystem::create_directories(directory);
    auto store = std::make_shared<voluntas::SqliteAgendaStore>();
    std::string error;
    if (!store->open((directory / "agenda.sqlite").string(), &error))
        throw std::runtime_error("cannot open Voluntas agenda: " + error);
    return ConsiliumCoordinator(std::move(pipeline),
        std::make_shared<voluntas::VoluntasEngine>(std::move(store)));
}

void ConsiliumCoordinator::project_voluntas_state(const voluntas::AgendaSnapshot& snap,
                                                    intentio::SystemState& state) {
    state.set("voluntas.open_items_count", std::to_string(snap.open_items_count));
    state.set("voluntas.active_items_count", std::to_string(snap.active_items_count));
    state.set("voluntas.closed_items_count", std::to_string(snap.closed_items_count));
    state.set("voluntas.deferred_items_count", std::to_string(snap.deferred_items_count));
    state.set("voluntas.blocked_items_count", std::to_string(snap.blocked_items_count));
    state.set("voluntas.has_active_item", snap.has_active_item);
    state.set("voluntas.active_item_id", std::to_string(snap.active_item_id));
    state.set("voluntas.active_item_summary", snap.active_item_summary);
    state.set("voluntas.reply_deferred", snap.reply_deferred);
    state.set("voluntas.forced_by_timeout", snap.forced_by_timeout);
    state.set("voluntas.next_wake_ms", std::to_string(snap.next_wake_ms));
}
TurnOutcome ConsiliumCoordinator::process_turn(const TurnInput& input) {
    TurnOutcome out;
    if(input.session_id.empty()){
        out.dispatch_errors.push_back({"","session_id required for process_turn"});
        return out;
    }
    auto query = input.query;
    project_voluntas_state(voluntas_->snapshot(input.now_ms, input.session_id), query.state);
    out.intentio_result = pipeline_->process(query);
    for(const auto& error:out.intentio_result.emission.errors)out.dispatch_errors.push_back({"",error});
    dispatch(input, out, *voluntas_);
    out.voluntas_snapshot = voluntas_->snapshot(input.now_ms, input.session_id);
    return out;
}
} // namespace simulacrum::consilium
