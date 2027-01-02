#pragma once
#include <algorithm>
#include <initializer_list>
#include <map>
#include <numeric>
#include <string>
#include <vector>

namespace simulacrum::consilium::detail {

// Rank only actions admitted by Intentio. A trait cannot supply missing evidence.
struct IntentSelection {
    std::string winner;
    std::map<std::string, double> scores;
};

inline IntentSelection select_input_intent(
    const std::vector<std::string>& candidates, const std::map<std::string,double>& traits,
    bool complex, double curiosity, double confusion, double vigilance,
    double exploration, double rest) {
    auto trait = [&](const char* key) {
        const auto it = traits.find(key);
        return it == traits.end() ? 0.5 : std::clamp(it->second, 0.0, 1.0);
    };
    IntentSelection result;
    auto rank = [&](const char* name, std::initializer_list<double> signals) {
        if (std::find(candidates.begin(), candidates.end(), name) == candidates.end()) return;
        const double score = std::accumulate(signals.begin(), signals.end(), 0.0) / signals.size();
        if (result.winner.empty() || score > result.scores.at(result.winner)) result.winner = name;
        result.scores.emplace(name, score);
    };
    // Combine the three curiosity signals once, without counting the trait three times.
    const double interest = (trait("curiosity") + curiosity + exploration) / 3;
    const double persistence = trait("persistence"), autonomy = trait("independence");
    const double pride = trait("pride"), caution = trait("caution");
    const double patience = trait("patience"), optimism = trait("optimism");
    const double humility = trait("humility");
    rank("chat.tidak_tahu", {1-interest, 1-persistence, 1-autonomy, 1-pride, humility,
                             caution, 1-optimism, confusion, vigilance, rest});
    rank("chat.reason", {interest, persistence, autonomy, pride, optimism, trait("courage"),
                         trait("composure"), caution, patience, 1-rest, complex ? 0.0 : 1.0});
    if (complex) {
        rank("task.plan", {interest, persistence, autonomy, caution, optimism, patience,
                           vigilance, trait("resilience"), 1-rest, 1.0});
        rank("task.delegate", {interest, persistence, caution, patience, confusion, 1.0});
    }
    return result;
}

} // namespace simulacrum::consilium::detail
