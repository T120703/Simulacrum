#include "contextus/runtime.hpp"
#include "discretio.hpp"
#include "consilium/runtime/memoria_intent_retriever.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace simulacrum::contextus {
namespace ci = consilium::intentio;

Runtime::Runtime(Profile profile, memoria::MemoriaConfig config,
                 ci::IntentDefinitionSet definitions, memoria::EmbeddingAdapter::Ptr embedder)
    : profile_(std::move(profile)) {
    bool recall = false;
    std::map<std::string, std::string> packs;
    for (const auto& rule : profile_.sources) {
        if (rule.intent_sector) {
            const auto& binding = *rule.intent_sector;
            excluded_sectors_.push_back(binding.sector_id);
            if (profile_.intent_enabled && rule.max_entries &&
                !packs.emplace(binding.pack_id, binding.template_id).second)
                throw std::invalid_argument("Duplicate intent pack " + binding.pack_id);
        }
        if (rule.use_memoria && rule.max_entries && profile_.memoria_enabled) {
            if (recall) throw std::invalid_argument("Runtime supports one shared recall source");
            recall = true;
        }
    }
    if (!recall && packs.empty()) return;
    if (profile_.memoria_storage_dir.empty())
        throw std::invalid_argument("Missing Memoria directory");
    for (const auto& item : config.sector_namespaces)
        if (item.second == "intentio") excluded_sectors_.push_back(item.first);
    config.storage_dir = profile_.memoria_storage_dir;
    const bool discretio = profile_.pipeline.strategy == IntentStrategy::Discretio;
    memoria::EmbeddingIdentityInfo identity;
    if (discretio && !packs.empty()) {
        if (!embedder || !embedder->ready())
            throw std::invalid_argument("Discretio requires an initialized embedding adapter");
        identity = embedder->effective_identity();
    }
    auto opened = store_.open(config, std::move(embedder));
    if (!opened.ok()) throw std::runtime_error("Memoria open: " + opened.error_message);
    if (discretio && !profile_.pipeline.negative_template.empty()) {
        auto schema = store_.schema().find_template(profile_.pipeline.negative_template);
        if (schema) excluded_sectors_.push_back(schema->policy.sector_id);
    }
    if (packs.empty()) return;

    for (const auto& rule : profile_.sources) {
        if (!rule.intent_sector || !rule.max_entries) continue;
        const auto& binding = *rule.intent_sector;
        const auto* schema = store_.schema().find_template(binding.template_id);
        if (!schema || schema->policy.sector_id != binding.sector_id)
            throw std::invalid_argument("Intent sector mismatch for " + binding.template_id);
    }
    if (discretio) {
        if (packs.size() != 1 || !definitions.packs.empty() || !definitions.records.empty() ||
            !definitions.config.gates.empty())
            throw std::invalid_argument("Discretio expects one output binding and bundled definitions");
        const auto& cfg = profile_.pipeline;
        auto negative = store_.schema().find_template(cfg.negative_template);
        if (!negative || negative->policy.sector_id ==
                store_.schema().find_template(packs.begin()->second)->policy.sector_id)
            throw std::invalid_argument("Discretio requires a distinct negative template sector");
        pipeline_ = make_discretio(store_, identity, cfg, packs.begin()->first, packs.begin()->second);
        return;
    }
    if (definitions.packs.empty()) {
        for (const auto& item : packs) {
            ci::IntentPackConfig pack;
            pack.pack_id = item.first;
            definitions.packs.push_back(pack);
        }
    }
    if (definitions.config.gates.empty()) {
        ci::GateConfig gate;
        gate.lane = "main";
        for (const auto& item : packs) gate.packs.push_back(item.first);
        definitions.config.gates.push_back(gate);
    }
    auto retriever = std::make_shared<consilium::runtime::MemoriaIntentRetriever>(store_, packs);
    auto recognizer = std::make_shared<ci::IntentRecognizer>(
        retriever, std::make_shared<ci::IntentDefinitionSet>(std::move(definitions)));
    pipeline_ = [recognizer](const std::string& text, Phase, IntentSession&) {
        ci::IntentQuery query;
        query.text = text;
        auto result = recognizer->process(query);
        if (!result.ok()) throw std::runtime_error("Consilium: " + result.error_message);
        IntentDecisions decisions;
        for (const auto& match : result.matches)
            if (match.accepted) decisions.push_back({match.pack_id, match.key, match.score});
        return decisions;
    };
}

Assembly Runtime::assemble(const Contextus& context, Time now, Phase phase,
                           const std::string& text, IntentSession& session,
                           IntentDecisions& decisions) const {
    bool processed = false;
    auto intent = [&](const IntentSector& sector) {
        if (!processed) {
            decisions = pipeline_(text, phase, session);
            processed = true;
        }
        std::vector<Entry> entries;
        for (const auto& decision : decisions) {
            if (decision.pack_id != sector.pack_id) continue;
            auto id = "intent/" + sector.pack_id + "/" + std::to_string(entries.size());
            entries.push_back({id, {}, decision.key, (decision.key.size()+3)/4,
                               static_cast<int>(decision.score * 1000000), {}});
        }
        return entries;
    };
    auto recall = [&](const std::string&) {
        memoria::RecallRequest request;
        request.query_text = text;
        request.token_budget = profile_.token_budget;
        const auto excluded = [&](const std::string& id) {
            return std::find(excluded_sectors_.begin(), excluded_sectors_.end(), id)
                   != excluded_sectors_.end();
        };
        std::vector<Entry> entries;
        for (const auto& id : store_.schema().sector_ids())
            if (!excluded(id)) request.sectors.push_back(id);
        if (request.sectors.empty()) return entries;
        auto recalled = store_.recall(request);
        if (!recalled.ok()) throw std::runtime_error("Memoria recall: " + recalled.error_message);
        for (const auto& hit : recalled.value.hits) {
            if (excluded(hit.record.system.sector_id)) continue;
            entries.push_back({"memoria/" + hit.record.system.memory_id, {}, hit.rendered_line,
                               hit.estimated_tokens, -static_cast<int>(entries.size()), {}});
        }
        return entries;
    };
    auto assembly = context.assemble_at(phase, profile_, now, intent, recall);
    std::stable_sort(decisions.begin(), decisions.end(),
                     [](const auto& a, const auto& b) { return a.score > b.score; });
    return assembly;
}

TurnResult Runtime::run_turn(const Contextus& context, Time now, const std::string& input,
                             const Generate& generate) const {
    IntentSession session;
    return run_turn(context, now, input, generate, session);
}

TurnResult Runtime::run_turn(const Contextus& context, Time now, const std::string& input,
                             const Generate& generate, IntentSession& session) const {
    auto next = session;
    TurnResult turn;
    turn.input = assemble(context, now, Phase::Input, input, next, turn.input_intents);
    turn.output = generate(input, turn.input);
    turn.after_output = assemble(context, now, Phase::AfterOutput, turn.output, next, turn.output_intents);
    session = std::move(next);
    return turn;
}

} // namespace simulacrum::contextus
