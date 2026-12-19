#pragma once
#include "intent-recognizer/intent_classifier.hpp"
#include "intent-recognizer/state_enricher.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>

namespace simulacrum::intent {

// =============================================================================
// FACADE UTAMA — sensor & decision-support, BUKAN actuator.
//
// process(IntentQuery) → IntentResult:
//   - matches        : kandidat teks/hybrid top-K
//   - state_matches  : trigger state yang fires
//   - state          : base_state yang sudah di-enrich
//
// Caller (Application / LAM Core) yang memutuskan tindakan: inject instruksi,
// pilih prosedur C-PROC, filter RAG, ubah sampling, logging, dll.
//
// Adapter boleh nullptr → hanya state-only intents yang aktif.
// =============================================================================
class IntentRecognizer {
public:
    IntentRecognizer(EmbeddingAdapter::Ptr adapter,
                     std::shared_ptr<const IntentDefinitionSet> defs);

    // Lifecycle prototype
    bool build_prototypes(std::string* error_out = nullptr);
    bool save_prototypes(const std::string& path) const;
    bool load_prototypes(const std::string& path);

    // API utama
    IntentResult process(const IntentQuery& query);

    // Konfigurasi
    void set_enabled(bool v) { enabled_.store(v, std::memory_order_release); }
    bool enabled() const     { return enabled_.load(std::memory_order_acquire); }
    void set_top_k(int k)    { top_k_.store(k, std::memory_order_release); }

    // Akses komponen (untuk custom enricher, diagnostik, dll)
    IntentClassifier& classifier() { return *classifier_; }
    StateEnricher&    enricher()   { return *enricher_; }

    IntentResult last_result() const;

private:
    EmbeddingAdapter::Ptr adapter_;
    std::shared_ptr<const IntentDefinitionSet> defs_;
    std::shared_ptr<IntentClassifier> classifier_;
    std::shared_ptr<StateEnricher>    enricher_;
    std::atomic<int>  top_k_{3};
    std::atomic<bool> enabled_{true};
    mutable std::mutex last_mutex_;
    IntentResult last_;
};

} // namespace simulacrum::intent