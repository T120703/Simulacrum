#pragma once
#include "consilium/intentio/types/intent_definition.hpp"
#include <atomic>
#include <map>
#include <string>
#include <vector>
namespace simulacrum::consilium::intentio {
class IntentionEmitter {
public:
 explicit IntentionEmitter(std::vector<IntentPackConfig> packs={},EmitConfig config={});
 void set_enabled(bool enabled){enabled_.store(enabled);}
 bool enabled() const {return enabled_.load();}
 EmissionBatch emit(const IntentResult&) const;
 std::string resolve_template(const std::string&,const SystemState&,const std::map<std::string,std::string>& aliases={},const std::map<std::string,std::string>& metadata={}) const;
private:
 friend class IntentPipeline;
 std::string default_profile_;
 std::vector<IntentPackConfig> packs_;EmitConfig config_;std::atomic<bool> enabled_{true};
};
}
