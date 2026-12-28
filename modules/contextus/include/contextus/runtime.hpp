#pragma once

#include "contextus/contextus.hpp"
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include "memoria/engine/memoria_store.hpp"

namespace simulacrum::contextus {

struct IntentSession {
    std::string pending;
    std::string focus;
};

struct IntentDecision {
    std::string pack_id;
    std::string key;
    double score;
    bool recovered = false;
};

using IntentDecisions = std::vector<IntentDecision>;
using IntentPipeline = std::function<IntentDecisions(const std::string&, Phase, IntentSession&)>;

struct TurnResult {
    Assembly input;
    std::string output;
    Assembly after_output;
    // Accepted decisions before assembly limits. Highest scoring decision first.
    IntentDecisions input_intents;
    IntentDecisions output_intents;
};

class Runtime {
public:
    using Generate = std::function<std::string(const std::string&, const Assembly&)>;
    Runtime(Profile profile, memoria::MemoriaConfig config,
            consilium::intentio::IntentDefinitionSet definitions = {},
            memoria::EmbeddingAdapter::Ptr embedder = {});

    // Both assemblies use the same caller-supplied logical turn time.
    TurnResult run_turn(const Contextus& context, Time now, const std::string& input,
                        const Generate& generate) const;

    // Keep one session per conversation. Commit only after both phases succeed.
    TurnResult run_turn(const Contextus&, Time, const std::string&, const Generate&,
                        IntentSession&) const;

private:
    Assembly assemble(const Contextus&, Time, Phase, const std::string&,
                      IntentSession&, IntentDecisions&) const;
    Profile profile_;
    memoria::MemoriaStore store_;
    IntentPipeline pipeline_;
    std::vector<std::string> excluded_sectors_;
};

} // namespace simulacrum::contextus
