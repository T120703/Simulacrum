#pragma once
#include "intent-recognizer/intent_definition.hpp"
#include "intent-recognizer/intent_types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// ACTION EXECUTOR — Eksekusi fungsi C++ & program eksternal dengan pagar policy
// =============================================================================

enum class ActionKind { Function, Program };

enum class ExecutionPolicy {
    Inherit,
    Auto,
    RequireConfirmation,
    Deny
};

inline const char* action_kind_name(ActionKind k) {
    switch (k) {
        case ActionKind::Function: return "function";
        case ActionKind::Program:  return "program";
    }
    return "unknown";
}

inline const char* execution_policy_name(ExecutionPolicy p) {
    switch (p) {
        case ExecutionPolicy::Inherit:             return "inherit";
        case ExecutionPolicy::Auto:                return "auto";
        case ExecutionPolicy::RequireConfirmation: return "confirm";
        case ExecutionPolicy::Deny:                return "deny";
    }
    return "unknown";
}

enum class ActionStatus {
    Success,
    PendingConfirmation,
    Rejected,
    Denied,
    Blocked,
    NotFound,
    Failed,
    TimedOut,
    Disabled,
    Error
};

enum class ConfirmationDecision { Approve, Reject, Defer };


inline const char* action_status_name(ActionStatus s) {
    switch (s) {
        case ActionStatus::Success:             return "success";
        case ActionStatus::PendingConfirmation: return "pending_confirmation";
        case ActionStatus::Rejected:            return "rejected";
        case ActionStatus::Denied:              return "denied";
        case ActionStatus::Blocked:             return "blocked";
        case ActionStatus::NotFound:            return "not_found";
        case ActionStatus::Failed:              return "failed";
        case ActionStatus::TimedOut:            return "timed_out";
        case ActionStatus::Disabled:            return "disabled";
        case ActionStatus::Error:               return "error";
    }
    return "unknown";
}

// Konteks & output untuk fungsi C++ yang didaftarkan di ActionExecutor
struct FunctionCallContext {
    std::string action_name;
    std::string function_name;
    std::vector<std::string>           args;
    std::map<std::string, std::string> named_args;
    const SystemState&                 state;
};

struct FunctionCallOutput {
    bool                               ok = true;
    int                                exit_code = 0;
    std::string                        output;
    std::string                        error;
    std::map<std::string, std::string> state_updates;
};

using ActionFunction = std::function<FunctionCallOutput(const FunctionCallContext&)>;
using ArgResolverFn  = std::function<std::string(const std::string& tpl, const SystemState& state)>;

// Konfigurasi pagar eksekusi global
struct ExecutorConfig {
    bool                     enabled                    = true;
    ExecutionPolicy          default_function_policy    = ExecutionPolicy::Auto;
    ExecutionPolicy          default_program_policy     = ExecutionPolicy::RequireConfirmation;
    bool                     allow_external_programs    = false;
    std::vector<std::string> allowed_programs;
    int                      default_timeout_ms         = 5000;
    size_t                   max_output_bytes           = 65536;
    int                      max_actions_per_run        = 8;
    bool                     write_diagnostics_to_state = true;
    bool                     expand_args_with_aliases   = true;
};

// Definisi aksi (baik yang dipicu otomatis oleh trigger/condition maupun dipanggil manual)
struct ActionDefinition {
    std::string                        name;
    ActionKind                         kind = ActionKind::Function;
    std::string                        target; // Nama fungsi terdaftar ATAU nama/path executable
    std::vector<std::string>           args;
    std::map<std::string, std::string> named_args;
    std::string                        working_dir;
    ExecutionPolicy                    policy = ExecutionPolicy::Inherit;
    int                                timeout_ms = 0; // 0 = pakai default_timeout_ms
    int                                priority = 0;   // Lebih besar dijalankan lebih dulu
    std::string                        output_state_key;
    bool                               trim_output = true;
    std::string                        description;

    // Pemicu otomatis saat execute() dipanggil. Jika keduanya kosong,
    // aksi hanya bisa dijalankan secara eksplisit lewat run_action().
    StateTrigger                            trigger;
    std::function<bool(const SystemState&)> condition;

    bool has_auto_trigger() const { return !trigger.empty() || static_cast<bool>(condition); }
};

// Permintaan konfirmasi yang ditahan oleh pagar RequireConfirmation
struct PendingAction {
    std::string                        request_id;
    std::string                        action_name;
    ActionKind                         kind = ActionKind::Function;
    std::string                        target;
    std::vector<std::string>           resolved_args;
    std::map<std::string, std::string> resolved_named_args;
    std::string                        working_dir;
    std::string                        description;
    std::string                        reason;
};

struct ActionResult {
    std::string                        action_name;
    ActionKind                         kind = ActionKind::Function;
    std::string                        target;
    ActionStatus                       status = ActionStatus::Success;
    int                                exit_code = 0;
    std::string                        output;
    std::string                        stderr_output;
    std::string                        error_message;
    std::string                        confirmation_id; // Diisi bila PendingConfirmation
    bool                               output_truncated = false;
    double                             elapsed_ms = 0.0;
    std::map<std::string, std::string> state_updates;

    bool ok() const { return status == ActionStatus::Success; }
    bool is_pending() const { return status == ActionStatus::PendingConfirmation; }
};

struct ExecutionBatch {
    std::vector<ActionResult>  results;
    std::vector<PendingAction> pending;
    SystemState                state; // State hasil setelah semua aksi Auto selesai
    double                     elapsed_ms = 0.0;

    bool has_pending() const { return !pending.empty(); }
};

class ActionExecutor {
public:
    using ConfirmationHandler = std::function<ConfirmationDecision(const PendingAction&)>;

    ActionExecutor() = default;
    explicit ActionExecutor(ExecutorConfig config);

    void set_config(const ExecutorConfig& cfg) { config_ = cfg; }
    const ExecutorConfig& config() const { return config_; }
    void set_enabled(bool v) { config_.enabled = v; }

    // Resolver eksternal opsional untuk alias. Tanpa ini, resolver bawaan
    // hanya mengekspansi placeholder {state.key} dan {state.key|fallback}.
    void set_arg_resolver(ArgResolverFn resolver);

    // Callback konfirmasi sinkron (opsional). Jika tidak diset, aksi RequireConfirmation
    // otomatis ditahan ke antrean pending (two-phase confirmation).
    void set_confirmation_handler(ConfirmationHandler handler);

    // Registrasi fungsi C++
    void register_function(std::string name, ActionFunction fn);
    void unregister_function(const std::string& name);
    bool has_function(const std::string& name) const;

    // Registrasi definisi aksi
    void register_action(ActionDefinition def);
    void unregister_action(const std::string& name);
    void clear_actions();
    bool has_action(const std::string& name) const;
    size_t action_count() const { return actions_.size(); }

    // Evaluasi semua aksi yang trigger/condition-nya aktif
    ExecutionBatch execute(const SystemState& state, const ActivationMap& activations = {});
    ExecutionBatch execute(const IntentResult& intent_result);

    // Jalankan satu aksi spesifik secara eksplisit (tetap melewati pagar policy & allowlist)
    ActionResult run_action(const std::string& action_name,
                            SystemState& state,
                            const ActivationMap& activations = {});

    // Alur two-phase confirmation untuk aksi yang tertahan
    ActionResult confirm(const std::string& request_id, SystemState* state_to_update = nullptr);
    ActionResult reject(const std::string& request_id, const std::string& reason = "");
    std::vector<PendingAction> pending_actions() const;
    bool has_pending(const std::string& request_id) const;
    size_t pending_count() const;
    void clear_pending();

private:
    struct PendingEntry {
        PendingAction    info;
        ActionDefinition def;
        SystemState      state_snapshot;
    };

    ExecutorConfig      config_;
    ArgResolverFn       arg_resolver_;
    ConfirmationHandler confirm_handler_;

    std::unordered_map<std::string, ActionFunction> functions_;
    std::vector<ActionDefinition>                   actions_;

    mutable std::mutex                             pending_mutex_;
    std::unordered_map<std::string, PendingEntry>  pending_;
    std::atomic<uint64_t>                          next_request_id_{1};

    void sort_actions();
    ExecutionPolicy effective_policy(const ActionDefinition& def) const;
    bool is_program_allowed(const std::string& target) const;
    std::string resolve_arg(const std::string& tpl, const SystemState& state) const;
    ActionResult evaluate_and_dispatch(const ActionDefinition& def,
                                       SystemState& state,
                                       std::vector<PendingAction>* pending_out);
    ActionResult invoke_now(const ActionDefinition& def,
                            const std::vector<std::string>& resolved_args,
                            const std::map<std::string, std::string>& resolved_named_args,
                            const std::string& working_dir,
                            const SystemState& state);
    ActionResult invoke_function(const ActionDefinition& def,
                                 const std::vector<std::string>& resolved_args,
                                 const std::map<std::string, std::string>& resolved_named_args,
                                 const SystemState& state);
    ActionResult invoke_program(const ActionDefinition& def,
                                const std::vector<std::string>& resolved_args,
                                const std::string& working_dir);
    void write_result_to_state(const ActionDefinition& def,
                               const ActionResult& res,
                               SystemState& state) const;
};

} // namespace simulacrum::intent