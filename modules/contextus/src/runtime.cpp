#include "contextus/runtime.hpp"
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
    auto opened = store_.open(config, std::move(embedder));
    if (!opened.ok()) throw std::runtime_error("Memoria open: " + opened.error_message);
    if (packs.empty()) return;

    for (const auto& rule : profile_.sources) {
        if (!rule.intent_sector || !rule.max_entries) continue;
        const auto& binding = *rule.intent_sector;
        const auto* schema = store_.schema().find_template(binding.template_id);
        if (!schema || schema->policy.sector_id != binding.sector_id)
            throw std::invalid_argument("Intent sector mismatch for " + binding.template_id);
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
    recognizer_ = std::make_unique<ci::IntentRecognizer>(
        retriever, std::make_shared<ci::IntentDefinitionSet>(std::move(definitions)));
}

Assembly Runtime::assemble(const Contextus& context, Time now, Phase phase,
                           const std::string& text) const {
    std::optional<ci::IntentResult> result;
    auto intent = [&](const IntentSector& sector) {
        if (!result) {
            ci::IntentQuery query;
            query.text = text;
            result = recognizer_->process(query);
            if (!result->ok()) throw std::runtime_error("Consilium: " + result->error_message);
        }
        std::vector<Entry> entries;
        for (const auto& match : result->matches) {
            if (!match.accepted || match.pack_id != sector.pack_id) continue;
            const auto id = "intent/" + sector.pack_id + "/" + std::to_string(entries.size());
            entries.push_back({id, {}, match.key, (match.key.size()+3)/4,
                               static_cast<int>(match.score * 1000000), {}});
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
    return context.assemble_at(phase, profile_, now, intent, recall);
}

TurnResult Runtime::run_turn(const Contextus& context, Time now, const std::string& input,
                             const Generate& generate) const {
    TurnResult turn;
    turn.input = assemble(context, now, Phase::Input, input);
    turn.output = generate(input, turn.input);
    turn.after_output = assemble(context, now, Phase::AfterOutput, turn.output);
    return turn;
}

} // namespace simulacrum::contextus
