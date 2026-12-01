#pragma once
#include "intent-injector/action_executor.hpp"
#include "intent-injector/instruction_injector.hpp"
#include "intent-injector/intent_recognizer.hpp"

#include <memory>
#include <string>

namespace simulacrum::intent {

// =============================================================================
// HELPER KONFIGURASI DARI IntentDefinitionSet (JSON v5 Phase 5 & Phase 6)
// =============================================================================
void configure_executor_from_definitions(ActionExecutor& executor,
                                         const IntentDefinitionSet& defs);

void configure_injector_from_definitions(InstructionInjector& injector,
                                         const IntentDefinitionSet& defs);

// =============================================================================
// INTENT EXECUTION PIPELINE (Opsional)
//
// Merangkai Phase 0..6 secara utuh tanpa mengubah sifat murni IntentRecognizer:
//   1. IntentRecognizer::process()        -> klasifikasi + trigger + enrich
//   2. ActionExecutor::execute()          -> fungsi/program Auto & tahan Pending
//   3. InstructionInjector::inject()      -> ekspansi alias teks panjang ke prompt LLM
//
// Bila ada aksi tertahan pagar konfirmasi (RequireConfirmation), caller dapat
// memanggil confirm_action(id, result) agar aksi berjalan dan final_prompt
// otomatis di-render ulang memakai output aksi terbaru.
// =============================================================================
struct PipelineResult {
    std::string     user_input;
    IntentResult    intent;
    ExecutionBatch  execution;
    InjectionResult injection;
    SystemState     state;        // State akhir setelah intent + aksi
    std::string     final_prompt; // Prompt siap kirim ke LLM

    bool ok() const { return intent.ok(); }
    bool has_pending_actions() const { return execution.has_pending(); }
};

class IntentPipeline {
public:
    IntentPipeline(EmbeddingAdapter::Ptr adapter,
                   std::shared_ptr<const IntentDefinitionSet> defs);

    // Lifecycle prototype
    bool build_prototypes(std::string* error_out = nullptr) { return recognizer_.build_prototypes(error_out); }
    bool save_prototypes(const std::string& path) const     { return recognizer_.save_prototypes(path); }
    bool load_prototypes(const std::string& path)           { return recognizer_.load_prototypes(path); }

    // Eksekusi penuh Phase 0 -> Phase 6
    PipelineResult process(const IntentQuery& query);

    // Alur two-phase confirmation + otomatis re-inject prompt LLM
    ActionResult confirm_action(const std::string& request_id, PipelineResult& result);
    ActionResult reject_action(const std::string& request_id,
                               PipelineResult& result,
                               const std::string& reason = "");

    // Akses komponen internal untuk kustomisasi (register_function, alias tambahan, dll.)
    IntentRecognizer&      recognizer() { return recognizer_; }
    ActionExecutor&        executor()   { return executor_; }
    InstructionInjector&   injector()   { return injector_; }
    VariableAliasRegistry& aliases()    { return *aliases_; }

    const IntentDefinitionSet& definitions() const { return *defs_; }

private:
    std::shared_ptr<const IntentDefinitionSet> defs_;
    VariableAliasRegistry::Ptr                 aliases_;
    IntentRecognizer                           recognizer_;
    ActionExecutor                             executor_;
    InstructionInjector                        injector_;

    static ActivationMap build_activation_map(const IntentResult& ir);
    InjectionResult run_injection(const std::string& user_input,
                                  const SystemState& state,
                                  const ActivationMap& act) const;
};

} // namespace simulacrum::intent