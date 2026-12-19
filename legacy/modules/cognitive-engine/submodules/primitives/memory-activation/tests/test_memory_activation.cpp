#include <cognitive/memory_activation/memory_activation.hpp>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <unordered_map>

using namespace simulacrum::cognitive;

namespace {

struct RichBackend final : IMemoryActivationBackend {
    std::unordered_map<std::string, MemoryActivationCandidate> records;
    std::vector<std::string> queries;

    void put(MemoryActivationCandidate candidate) { records[candidate.id] = std::move(candidate); }
    bool is_available() const override { return true; }

    std::vector<MemoryActivationCandidate> fetch_mandatory(const CompiledRetrievalPlan&) override {
        std::vector<MemoryActivationCandidate> out;
        for (const auto& entry : records) if (entry.second.is_mandatory) out.push_back(entry.second);
        return out;
    }
    std::vector<MemoryActivationCandidate> search_semantic(
            const CompiledRetrievalPlan& plan, const std::string& query) override {
        queries.push_back(query);
        std::vector<MemoryActivationCandidate> out;
        for (const auto& entry : records) {
            const auto& record = entry.second;
            if (record.is_mandatory || record.layer == "deep") continue;
            if (!plan.target_storage_groups.empty() &&
                std::find(plan.target_storage_groups.begin(), plan.target_storage_groups.end(), record.storage_group) ==
                    plan.target_storage_groups.end()) continue;
            if (record.relevance >= 0.20) out.push_back(record);
        }
        return out;
    }
    std::vector<MemoryActivationCandidate> traverse_associations(
            const CompiledRetrievalPlan&, const std::vector<std::string>& anchors) override {
        std::vector<MemoryActivationCandidate> out;
        for (const auto& entry : records) {
            const auto& record = entry.second;
            for (const auto& anchor : anchors) {
                if (std::find(record.anchor_sources.begin(), record.anchor_sources.end(), anchor) == record.anchor_sources.end()) continue;
                auto copy = record;
                copy.graph_hop_depth = 1;
                out.push_back(std::move(copy));
                break;
            }
        }
        return out;
    }
    std::vector<MemoryActivationCandidate> fetch_by_ids(const std::vector<std::string>& ids) override {
        std::vector<MemoryActivationCandidate> out;
        for (const auto& id : ids) {
            const auto it = records.find(id);
            if (it != records.end()) out.push_back(it->second);
        }
        return out;
    }
};

struct LegacyBackend final : IMemoryActivationBackend {
    std::vector<MemoryActivationCandidate> retrieve(const RecallOperation& operation,
                                                     const RetrievalPolicy&) override {
        assert(operation.intention == "planning" && !operation.terms.empty());
        return {
            {"old", "blue bicycle", 0.9, std::chrono::system_clock::now() - std::chrono::hours(24 * 365), {}},
            {"new", "blue bicycle commute", 0.8, std::chrono::system_clock::now(), {}},
            {"bad", "noise", std::numeric_limits<double>::quiet_NaN(), {}, {}}
        };
    }
};

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void expect(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("FAIL: " + message);
}

void test_legacy_api_compatibility() {
    LegacyBackend backend;
    MemoryActivationEngine engine(backend);
    RetrievalPolicy policy;
    policy.max_results = 1;
    policy.min_score = 0.1;
    auto frame = engine.activate("planning", "Blue bicycle", policy);
    assert(frame.memories.size() == 1 && frame.memories.front().memory.id == "old");
    assert(engine.current_frame().has_value());
    assert(GroundingValidator{}.validate(frame, "Blue bicycle").valid);
    const auto unsupported = GroundingValidator{}.validate(frame, "Blue automobile");
    assert(!unsupported.valid && !unsupported.unsupported_claims.empty());
    engine.activate("planning", "", policy);
    assert(!engine.current_frame().has_value());
    assert(!RecallInstructionCompiler{}.compile("x", "y", 0));
}

void test_semantic_gate_and_anchor_decay() {
    const auto now = std::chrono::system_clock::now();
    const auto current_ms = now_ms();

    MemoryActivationCandidate weak;
    weak.id = "M-WEAK";
    weak.content = "Lexically similar distractor.";
    weak.relevance = 0.0;
    weak.storage_group = "fact";
    weak.domain = "Project";
    weak.updated_at_ms = current_ms;

    MemoryActivationRequest score_request;
    score_request.domain = "Project";
    CompiledRetrievalPlan score_plan;
    score_plan.request = score_request;
    score_plan.preferred_kinds = {"fact"};
    MemoryActivationConfig score_config;
    const auto weak_score = ActivationScorer{}.score_breakdown(weak, score_plan, score_config, now);
    expect(weak_score.contextual > 0.0 && weak_score.cognitive_demand > 0.0,
           "control test needs positive non-semantic features");
    expect(weak_score.total == 0.0, "zero semantic evidence must not create additive relevance");

    weak.is_mandatory = true;
    const auto mandatory_score = ActivationScorer{}.score_breakdown(weak, score_plan, score_config, now);
    expect(mandatory_score.total == 1.0, "mandatory candidate keeps its hard score");

    auto backend = std::make_shared<RichBackend>();
    MemoryActivationCandidate anchor;
    anchor.id = "M-ANCHOR";
    anchor.content = "Verified anchor memory.";
    anchor.relevance = 0.80;
    anchor.storage_group = "fact";
    anchor.domain = "Project";
    anchor.topic_id = "T-GATE";
    anchor.updated_at_ms = current_ms;
    backend->put(anchor);

    MemoryActivationCandidate below_gate = anchor;
    below_gate.id = "M-BELOW-GATE";
    below_gate.content = "High-context low-semantic distractor.";
    below_gate.relevance = 0.54;
    backend->put(below_gate);

    MemoryActivationCandidate neighbor = anchor;
    neighbor.id = "M-NEIGHBOR";
    neighbor.content = "Associated neighbor memory.";
    neighbor.relevance = 0.40;
    neighbor.layer = "deep";
    neighbor.anchor_sources = {anchor.id};
    backend->put(neighbor);

    MemoryActivationConfig config;
    config.activation_threshold = 0.30;
    config.min_score = 0.15;
    config.min_semantic_gate = 0.55;
    MemoryActivationEngine engine(config, backend);

    MemoryActivationRequest request;
    request.intention_id = 90;
    request.intention = "associate";
    request.operation = RecallOperationKind::Associate;
    request.compile_mode = QueryCompileMode::InstructionPlusGraph;
    request.query = "verified project fact";
    request.topic_id = "T-GATE";
    request.domain = "Project";
    request.now_ms = current_ms;
    const auto frame = engine.activate(request);

    expect(std::find(frame.anchor_ids.begin(), frame.anchor_ids.end(), anchor.id) != frame.anchor_ids.end(),
           "semantic anchor should be traversed");
    expect(std::find(frame.anchor_ids.begin(), frame.anchor_ids.end(), below_gate.id) == frame.anchor_ids.end(),
           "sub-gate candidate must not become an H-CSR anchor");
    expect(std::none_of(frame.memories.begin(), frame.memories.end(), [&](const auto& item) {
        return item.memory.id == below_gate.id;
    }), "sub-gate candidate must not become active");
    expect(std::none_of(frame.primed_memories.begin(), frame.primed_memories.end(), [&](const auto& item) {
        return item.memory.id == below_gate.id;
    }), "sub-gate candidate must not be primed");

    const auto anchor_item = std::find_if(frame.memories.begin(), frame.memories.end(), [&](const auto& item) {
        return item.memory.id == anchor.id;
    });
    const auto neighbor_item = std::find_if(frame.memories.begin(), frame.memories.end(), [&](const auto& item) {
        return item.memory.id == neighbor.id;
    });
    expect(anchor_item != frame.memories.end() && neighbor_item != frame.memories.end(),
           "anchor and linked neighbor should both activate");
    expect(std::abs(neighbor_item->memory.relevance - 0.72) < 1e-9,
           "one-hop relevance should decay from anchor similarity");
    expect(neighbor_item->score < anchor_item->score,
           "association score must stay below its semantic anchor");
}

void test_relative_dropoff_cutoff() {
    auto backend = std::make_shared<RichBackend>();
    const auto current_ms = now_ms();
    MemoryActivationCandidate top;
    top.id = "M-PEAK";
    top.content = "Peak verified memory.";
    top.relevance = 0.90;
    top.storage_group = "fact";
    top.epistemic = "user_fact";
    top.updated_at_ms = current_ms;
    backend->put(top);

    MemoryActivationCandidate tail = top;
    tail.id = "M-TAIL";
    tail.content = "Lower-ranked verified memory.";
    tail.relevance = 0.60;
    backend->put(tail);

    MemoryActivationConfig config;
    config.activation_threshold = 0.20;
    config.min_semantic_gate = 0.20;
    MemoryActivationEngine engine(config, backend);
    MemoryActivationRequest request;
    request.intention_id = 91;
    request.intention = "answer";
    request.operation = RecallOperationKind::Answer;
    request.query = "memory peak retrieval";
    request.now_ms = current_ms;
    const auto frame = engine.activate(request);

    expect(std::any_of(frame.memories.begin(), frame.memories.end(), [](const auto& item) {
        return item.memory.id == "M-PEAK";
    }), "top semantic hit remains active");
    expect(std::none_of(frame.memories.begin(), frame.memories.end(), [](const auto& item) {
        return item.memory.id == "M-TAIL";
    }), "semantic tail outside relative drop-off must not be active");
    expect(std::any_of(frame.primed_memories.begin(), frame.primed_memories.end(), [](const auto& item) {
        return item.memory.id == "M-TAIL";
    }), "dropped semantic tail remains available as primed evidence");
    expect(std::abs(frame.top_semantic_score - 0.90) < 1e-9 &&
           std::abs(frame.background_median_score - 0.60) < 1e-9 &&
           std::abs(frame.peak_separation - 0.30) < 1e-9,
           "frame records raw top, background median, and peak separation");
}

void test_identifier_coverage_abstention() {
    MemoryActivationFrame frame;
    frame.query = "Which NVIDIA H100 HBM3 accelerator?";
    MemoryActivationCandidate evidence;
    evidence.id = "M-GPU-CONTEXT";
    evidence.content = "CUDA toolkit support for NVIDIA accelerator hardware.";
    evidence.epistemic = "user_fact";
    frame.memories.push_back({evidence, 0.9, RetrievalChannel::Semantic, MemoryItemState::Active, {}});

    const auto assessment = GroundingValidator{}.evaluate(frame);
    expect(assessment.status == GroundingStatus::Insufficient && assessment.must_state_unknown,
           "missing specific GPU identifiers must force abstention despite topical evidence");

    frame.memories.front().memory.content = "NVIDIA H100 HBM3 accelerator reference.";
    const auto covered = GroundingValidator{}.evaluate(frame);
    expect(covered.status == GroundingStatus::Grounded && !covered.must_state_unknown,
           "identifier-complete memory evidence remains grounded");
}

void test_peak_separation_abstention() {
    MemoryActivationFrame frame;
    frame.query = "how can memory eviction affect context";
    frame.top_semantic_score = 0.80;
    frame.background_median_score = 0.78;
    frame.peak_separation = 0.02;
    MemoryActivationCandidate evidence;
    evidence.id = "M-LOW-PEAK";
    evidence.content = "Unrelated storage policy.";
    evidence.epistemic = "user_fact";
    frame.memories.push_back({evidence, 0.8, RetrievalChannel::Semantic, MemoryItemState::Active, {}});

    const auto unsupported = GroundingValidator{}.evaluate(frame);
    expect(unsupported.status == GroundingStatus::Insufficient && unsupported.must_state_unknown,
           "flat semantic scores and low salient coverage must force abstention");

    frame.memories.front().memory.content = "Memory eviction policy.";
    const auto salient = GroundingValidator{}.evaluate(frame);
    expect(salient.status == GroundingStatus::Grounded,
           "sufficient generic salient-term coverage should avoid peak-only abstention");
}

void test_full_channels_frames_grounding_and_refresh() {
    auto backend = std::make_shared<RichBackend>();
    MemoryActivationCandidate rule;
    rule.id = "M-RULE";
    rule.storage_group = "instruction";
    rule.is_mandatory = true;
    rule.blocks_action = true;
    rule.applies_to_actions = {"fs_write"};
    rule.relevance = 0.02;
    rule.content = "Dilarang menulis tanpa izin.";
    backend->put(rule);

    MemoryActivationCandidate procedure;
    procedure.id = "M-PROC";
    procedure.storage_group = "procedure";
    procedure.topic_id = "T-RAM";
    procedure.relevance = 0.72;
    procedure.updated_at_ms = now_ms();
    procedure.content = "Gunakan sequential mode saat RAM terbatas.";
    backend->put(procedure);

    MemoryActivationCandidate experience;
    experience.id = "E-EXP";
    experience.storage_group = "experience_anchor";
    experience.topic_id = "T-RAM";
    experience.relevance = 0.78;
    experience.updated_at_ms = procedure.updated_at_ms;
    experience.anchor_sources = {"M-PROC"};
    experience.content = "Kegagalan inference akibat OOM RAM teratasi.";
    backend->put(experience);

    MemoryActivationConfig config;
    config.activation_threshold = 0.60;
    MemoryActivationEngine engine(config, backend);
    GroundingValidator validator(config.grounding);

    MemoryActivationRequest tool;
    tool.intention_id = 10;
    tool.intention = "10";
    tool.operation = RecallOperationKind::Execute;
    tool.query = "simpan perubahan konfigurasi";
    tool.tier = "tool";
    tool.action_hint = "fs_write";
    tool.now_ms = now_ms();
    auto tool_frame = engine.activate(tool);
    assert(tool_frame.mandatory_ids.size() == 1 && tool_frame.mandatory_ids.front() == "M-RULE");
    const auto blocked = validator.evaluate(tool_frame, "fs_write");
    assert(blocked.status == GroundingStatus::MandatoryBlocked && blocked.blocked_by_instruction);

    MemoryActivationCandidate by_id;
    by_id.id = "M-BY-ID";
    by_id.storage_group = "fact";
    by_id.relevance = 0.30;
    by_id.content = "Memory loaded by explicit ID.";
    backend->put(by_id);
    auto id_request = tool;
    id_request.intention_id = 11;
    id_request.action_hint.clear();
    id_request.mandatory_ids = {"M-BY-ID"};
    const auto id_frame = engine.activate(id_request);
    assert(std::any_of(id_frame.memories.begin(), id_frame.memories.end(), [](const auto& item) {
        return item.memory.id == "M-BY-ID" && item.channel == RetrievalChannel::ById;
    }));

    MemoryActivationRequest planner;
    planner.intention_id = 20;
    planner.intention = "20";
    planner.operation = RecallOperationKind::Diagnose;
    planner.query = "kegagalan inference RAM";
    planner.topic_id = "T-RAM";
    planner.tier = "planner";
    planner.now_ms = now_ms();
    auto plan_frame = engine.activate(planner);
    assert(plan_frame.memories.size() >= 2);
    assert(std::none_of(plan_frame.memories.begin(), plan_frame.memories.end(), [](const auto& item) {
        return item.memory.id == "M-RULE";
    }));
    assert(engine.get_frame_for_intention(10).has_value());
    assert(engine.get_frame_for_intention(20).has_value());
    assert(validator.evaluate(plan_frame).status == GroundingStatus::Grounded);
    const auto expected_diagnose_query =
        std::string("task: search result | query: ") + planner.query;
    assert(std::find(backend->queries.begin(), backend->queries.end(), expected_diagnose_query) != backend->queries.end());
    assert(RecallInstructionCompiler::task_prefix_for(RecallOperationKind::Execute) ==
           "task: search result | query: ");

    procedure.lifecycle_status = "superseded";
    procedure.updated_at_ms = now_ms() + 1;
    backend->put(procedure);
    planner.now_ms = now_ms() + 2;
    const auto refreshed = engine.ensure_fresh_frame(planner);
    assert(refreshed.generation > plan_frame.generation);
    assert(std::none_of(refreshed.memories.begin(), refreshed.memories.end(), [](const auto& item) {
        return item.memory.id == "M-PROC";
    }));

    MemoryActivationFrame empty;
    const auto empty_assessment = validator.evaluate(empty);
    assert(empty_assessment.status == GroundingStatus::Empty && empty_assessment.must_state_unknown);
    MemoryActivationFrame insufficient;
    ActivatedMemory primed;
    primed.memory.id = "M-PRIMED";
    primed.item_state = MemoryItemState::Primed;
    insufficient.primed_memories.push_back(primed);
    assert(validator.evaluate(insufficient).status == GroundingStatus::Insufficient);

    MemoryActivationCandidate hypothesis;
    hypothesis.id = "M-HYP";
    hypothesis.epistemic = "hypothesis";
    hypothesis.content = "Dugaan awal.";
    MemoryActivationFrame hypothesis_frame;
    hypothesis_frame.memories.push_back({hypothesis, 0.8, RetrievalChannel::Semantic, MemoryItemState::Active, {}});
    assert(validator.evaluate(hypothesis_frame).status == GroundingStatus::HypothesisOnly);
    hypothesis_frame.memories.front().memory.has_conflict = true;
    assert(validator.evaluate(hypothesis_frame).status == GroundingStatus::ConflictDetected);

    engine.mark_memory_changed("E-EXP");
    assert(engine.get_frame_for_intention(20)->state == ActivationState::Stale);
    planner.intention_id = 30;
    planner.now_ms = now_ms() + 3;
    (void)engine.activate(planner);
    engine.mark_memory_changed("M-NEW");
    assert(engine.get_frame_for_intention(30)->state == ActivationState::Stale);
    engine.release_intention_frame(10);
    assert(!engine.get_frame_for_intention(10).has_value());
}

} // namespace

int main() {
    test_legacy_api_compatibility();
    test_semantic_gate_and_anchor_decay();
    test_relative_dropoff_cutoff();
    test_identifier_coverage_abstention();
    test_peak_separation_abstention();
    test_full_channels_frames_grounding_and_refresh();
    std::cout << "[PASS] cognitive_memory_activation_tests\n";
    return 0;
}
