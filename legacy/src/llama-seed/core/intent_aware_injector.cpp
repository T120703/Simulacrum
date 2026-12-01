#include "llama-seed/core/intent_aware_injector.hpp"
#include <algorithm>

namespace llamaseed {

IntentAwareInjector::IntentAwareInjector(std::shared_ptr<IntentClassifier> classifier, std::shared_ptr<InstructionInjector> injector)
    : classifier_(std::move(classifier)), injector_(std::move(injector)) {
    mapper_ = [](const std::vector<IntentMatch>& matches, InjectionState& state) {
        if (matches.empty()) return;
        state.set("intent_primary", matches[0].key);
        state.set("intent_confidence", matches[0].score);
        state.set("intent_count", static_cast<int>(matches.size()));
        for (const auto& m : matches) {
            if (m.score > 0.6f) state.set("has_intent_" + m.key, true);
        }
    };
}

InjectionResult IntentAwareInjector::process(const std::string& user_input, const InjectionState& base_state) {
    last_state_ = base_state;
    last_matches_.clear();
    if (classifier_ && !classifier_->empty()) {
        last_matches_ = classifier_->search(user_input, intent_top_k_);
        if (!last_matches_.empty() && last_matches_[0].score >= min_confidence_) {
            enrich_state_with_intent(last_state_, last_matches_);
        }
    }
    if (injector_) {
        return injector_->inject_detailed(user_input, last_state_);
    }
    InjectionResult result;
    result.final_user_message = user_input;
    result.enabled = false;
    return result;
}

std::string IntentAwareInjector::inject(const std::string& user_input, const InjectionState& base_state) {
    return process(user_input, base_state).final_user_message;
}

void IntentAwareInjector::set_intent_mapper(IntentStateMapper mapper) { mapper_ = std::move(mapper); }
void IntentAwareInjector::set_min_confidence(float threshold) { min_confidence_ = threshold; }
void IntentAwareInjector::set_intent_top_k(int k) { intent_top_k_ = k; }

void IntentAwareInjector::enrich_state_with_intent(InjectionState& state, const std::vector<IntentMatch>& matches) {
    if (mapper_) mapper_(matches, state);
}

} // namespace llamaseed