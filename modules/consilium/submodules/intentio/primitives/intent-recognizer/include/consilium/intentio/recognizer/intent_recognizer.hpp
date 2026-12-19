#pragma once
#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include "consilium/intentio/types/intent_definition.hpp"
#include <atomic>
#include <memory>
#include <vector>
namespace simulacrum::consilium::intentio {
struct ProceduralStep { std::string text; size_t step_order=0; };
class ProceduralStepStream {
public:
 std::vector<ProceduralStep> push(const std::string& delta);
 std::vector<ProceduralStep> flush();
 void reset();
private:
 std::string buffer_;
 size_t order_=0;
 std::vector<ProceduralStep> consume(bool final);
};
class IntentRecognizer {
public:
 IntentRecognizer(std::shared_ptr<IIntentRetriever>,std::shared_ptr<const IntentDefinitionSet>);
 IntentResult process(const IntentQuery&) const;
 void set_enabled(bool value){enabled_.store(value);}
 bool enabled() const {return enabled_.load();}
private:
 std::shared_ptr<IIntentRetriever> retriever_;
 std::shared_ptr<const IntentDefinitionSet> defs_;
 std::atomic<bool> enabled_{true};
 std::vector<Unit> split(const IntentQuery&) const;
};
}
