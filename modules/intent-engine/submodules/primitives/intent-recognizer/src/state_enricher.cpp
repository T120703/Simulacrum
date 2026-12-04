#include "intent-recognizer/state_enricher.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace simulacrum::intent {

StateEnricher::StateEnricher(std::shared_ptr<const IntentDefinitionSet> defs)
    : defs_(std::move(defs)) {
    if (!defs_) throw std::invalid_argument("IntentDefinitionSet tidak boleh null");
}

std::string StateEnricher::expand(const std::string& tpl,
                                  const IntentMatch& m,
                                  const SystemState& base) {
    std::string out;
    out.reserve(tpl.size());
    size_t i = 0;
    while (i < tpl.size()) {
        if (tpl[i] == '{') {
            const size_t close = tpl.find('}', i + 1);
            if (close != std::string::npos) {
                const std::string token = tpl.substr(i + 1, close - i - 1);
                if (token == "key")   { out += m.key; i = close + 1; continue; }
                if (token == "score") {
                    std::ostringstream oss;
                    oss << std::fixed << std::setprecision(3) << m.score;
                    out += oss.str();
                    i = close + 1;
                    continue;
                }
                if (token.rfind("state.", 0) == 0) {
                    out += base.get_string(token.substr(6));
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(tpl[i]);
        ++i;
    }
    return out;
}

SystemState StateEnricher::enrich(const std::vector<IntentMatch>& accepted,
                                  const SystemState& base) const {
    SystemState out = base;

    if (default_enabled_) {
        // Diagnostik mengikuti urutan primary (teks dulu).
        if (defs_->emit_diagnostics) {
            if (!accepted.empty()) {
                out.set("intent.primary",    accepted.front().key);
                out.set("intent.confidence", accepted.front().score);
                out.set("intent.count",      static_cast<int>(accepted.size()));
                out.set("intent.source",     intent_source_name(accepted.front().source));
            }
            for (const auto& m : accepted) {
                out.set("intent.has." + m.key, true);
            }
        }

        // Prioritas nilai: base_state menang → stage lebih DALAM menang →
        // dalam stage sama, urutan accepted (skor tertinggi / teks dulu) menang.
        std::vector<const IntentMatch*> ordered;
        ordered.reserve(accepted.size());
        for (const auto& m : accepted) ordered.push_back(&m);
        std::stable_sort(ordered.begin(), ordered.end(),
                         [](const IntentMatch* a, const IntentMatch* b) {
                             return a->stage > b->stage;
                         });

        for (const IntentMatch* m : ordered) {
            const IntentDefinition* def = defs_->find(m->key);
            if (!def) continue;
            for (const auto& [k, tpl] : def->state_enrichment) {
                if (!out.has(k)) out.set(k, expand(tpl, *m, base));
            }
        }
    }

    if (custom_) custom_(accepted, base, out);
    return out;
}

} // namespace simulacrum::intent