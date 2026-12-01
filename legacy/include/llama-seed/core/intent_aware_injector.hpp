#pragma once
#include "llama-seed/core/intent_classifier.hpp"
#include "llama-seed/core/instruction_injector.hpp"
#include <memory>
#include <string>
#include <functional>
#include <vector>

namespace llamaseed {

class IntentAwareInjector {
public:
    IntentAwareInjector(std::shared_ptr<IntentClassifier> classifier, std::shared_ptr<InstructionInjector> injector);
    InjectionResult process(const std::string& user_input, const InjectionState& base_state);
    std::string inject(const std::string& user_input, const InjectionState& base_state);
    using IntentStateMapper = std::function<void(const std::vector<IntentMatch>& matches, InjectionState& state)>;
    void set_intent_mapper(IntentStateMapper mapper);
    void set_min_confidence(float threshold);
    void set_intent_top_k(int k);
    const std::vector<IntentMatch>& last_matches() const { return last_matches_; }
    const InjectionState& last_state() const { return last_state_; }
private:
    std::shared_ptr<IntentClassifier> classifier_;
    std::shared_ptr<InstructionInjector> injector_;
    IntentStateMapper mapper_;
    float min_confidence_ = 0.6f;
    int intent_top_k_ = 3;
    std::vector<IntentMatch> last_matches_;
    InjectionState last_state_;
    void enrich_state_with_intent(InjectionState& state, const std::vector<IntentMatch>& matches);
};

} // namespace llamaseed