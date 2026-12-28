#pragma once
#include "memoria/memoria.hpp"
#include "persona/persona.hpp"
#include <set>

namespace simulacrum::consilium::behavior {
using Values = std::map<std::string,double>;
using Json = memoria::Json;
struct Context {
    std::string query, language="id", topic, intent, goal;
    std::set<std::string> tags;
    double semantic_similarity=0, relation_similarity=0;
    bool interrupted=false, voice=false, lexical_only=true;
    std::vector<float> query_embedding; // Nonempty selects strict vector search.
    bool explain=false;
    bool serious() const { return tags.count("serious") || tags.count("urgent_danger"); }
};
enum class Phase { Opening, Main, Closing };
struct Plan {
    std::string primary, exemplar, response, strategy;
    std::vector<std::string> guidance;
    Values secondary, expressed, baseline, target, opening, main, closing;
    std::set<std::string> simulated;
    Json trace=Json::object();
    double score=0, continuity=0;
private:
    friend class Session;
    const class Session* owner=nullptr;
    uint64_t turn=0, time=0;
    Context context;
    std::string profile;
    std::map<std::string,int> cooldowns;
};
class Session {
public:
    Session(const memoria::MemoriaStore&, const Json& dimensions, const Json& traits,
            uint32_t seed=1, double temperature=0);
    Plan preview(const persona::PersonaState&, const Context&) const;
    void commit(const Plan&, Phase delivered=Phase::Closing);
private:
    const memoria::MemoriaStore& store;
    Json axes;
    std::set<std::string> descriptive;
    uint32_t seed;
    double temperature;
    uint64_t turn=0, time=0;
    Values last, previous_emotion;
    std::string strategy, profile;
    Context previous;
    std::map<std::string,int> cooldowns;
    void express(Plan&, const persona::PersonaState&, const std::vector<Json>& patterns) const;
};
}
