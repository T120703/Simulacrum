#pragma once

#include "contextus/contextus.hpp"
#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include "memoria/engine/memoria_store.hpp"

namespace simulacrum::contextus {

struct TurnResult {
    Assembly input;
    std::string output;
    Assembly after_output;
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

private:
    Assembly assemble(const Contextus&, Time, Phase, const std::string&) const;
    Profile profile_;
    memoria::MemoriaStore store_;
    std::unique_ptr<consilium::intentio::IntentRecognizer> recognizer_;
    std::vector<std::string> excluded_sectors_;
};

} // namespace simulacrum::contextus
