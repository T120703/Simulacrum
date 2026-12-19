#pragma once
#include "intent-recognizer/intent_definition.hpp"
#include "intent-recognizer/intent_types.hpp"
#include <functional>
#include <memory>

namespace simulacrum::intent {

// Q1=C: default enricher internal + callback custom (berjalan SETELAH default).
//
// Aturan prioritas default:
//   1. Nilai yang sudah ada di base_state TIDAK di-overwrite.
//   2. Match ber-skor lebih tinggi menang atas match ber-skor lebih rendah.
//
// Placeholder pada template state_enrichment:
//   {key}        → key intent
//   {score}      → skor (3 desimal)
//   {state.NAMA} → nilai dari base_state (kosong bila tidak ada)
class StateEnricher {
public:
    using EnrichFn = std::function<void(const std::vector<IntentMatch>& accepted,
                                        const SystemState& base,
                                        SystemState& out)>;

    explicit StateEnricher(std::shared_ptr<const IntentDefinitionSet> defs);

    void set_default_enabled(bool v) { default_enabled_ = v; }
    void set_enricher(EnrichFn fn)   { custom_ = std::move(fn); }

    SystemState enrich(const std::vector<IntentMatch>& accepted,
                       const SystemState& base) const;

private:
    std::shared_ptr<const IntentDefinitionSet> defs_;
    bool     default_enabled_ = true;
    EnrichFn custom_;

    static std::string expand(const std::string& tpl,
                              const IntentMatch& m,
                              const SystemState& base);
};

} // namespace simulacrum::intent