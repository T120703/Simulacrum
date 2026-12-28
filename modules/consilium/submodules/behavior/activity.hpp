#pragma once
#include "consilium/behavior.hpp"
#include <algorithm>
#include <tuple>

namespace simulacrum::consilium::behavior::detail {
constexpr int64_t quiet_ms = 60000;
constexpr size_t candidate_limit = 4;
enum class Activity { Rest, Remember, Daydream, Explore };

inline bool needs_rest(const persona::PersonaState& state) {
    return state.emotion.vigilance>=0.8 || state.emotion.negative.intensity>=0.8;
}

inline Activity choose(const persona::PersonaState& state, size_t notes, int64_t quiet,
                       bool device_busy, bool agenda_ready) {
    const auto& e=state.emotion;
    if (quiet<quiet_ms || device_busy || agenda_ready || !notes || needs_rest(state)) return Activity::Rest;
    if (notes==1) return Activity::Remember;
    return e.positive.intensity>e.negative.intensity ? Activity::Daydream : Activity::Explore;
}

inline bool eligible(const memoria::MemoryRecord& record) {
    return record.system.template_id=="atomic.fact" &&
           record.system.lifecycle_status=="active" && !record.system.has_conflict &&
           record.metadata.value("inject_to_llm",true) &&
           record.metadata.value("domain","")=="explicit-user-note";
}

inline std::vector<memoria::MemoryRecord> candidates(std::vector<memoria::MemoryRecord> facts) {
    facts.erase(std::remove_if(facts.begin(),facts.end(),[](const auto& f){
        return !eligible(f) || !f.llm_content.contains("text") || !f.llm_content["text"].is_string()
            || f.llm_content["text"].template get_ref<const std::string&>().empty();
    }),facts.end());
    auto newest=[](const auto& a,const auto& b) {
        return std::tie(a.system.created_at,a.system.memory_id)>
               std::tie(b.system.created_at,b.system.memory_id);
    };
    const auto count=std::min(facts.size(),candidate_limit);
    std::partial_sort(facts.begin(),facts.begin()+count,facts.end(),newest);
    facts.resize(count);
    return facts;
}
}
