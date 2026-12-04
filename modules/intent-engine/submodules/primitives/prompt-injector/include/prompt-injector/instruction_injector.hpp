#pragma once
#include "intent-recognizer/intent_types.hpp"
#include "prompt-injector/variable_alias.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// HELPER OPSIONAL (Q3=A) — TIDAK dipanggil oleh IntentRecognizer.
// Caller memutuskan sendiri kapan memakainya, memakai SystemState yang sama.
// =============================================================================

enum class InjectionPosition { Prefix, Suffix, Wrap, Replace, Custom };

struct InjectionConfig {
    bool              enabled = true;
    InjectionPosition position = InjectionPosition::Prefix;
    size_t            max_instruction_chars = 500; // 0 = tanpa batas (cocok untuk alias teks panjang)
    int               max_active_rules = 4;
    std::string       separator = "\n";
    std::string       custom_template;
    std::string       default_open_tag  = "[INSTRUKSI]";
    std::string       default_close_tag = "";
    bool              expand_aliases = true;
    size_t            max_alias_depth = 8;
};

struct InjectionRule {
    std::string name;
    std::function<bool(const SystemState&)>        condition;
    std::function<std::string(const SystemState&)> instruction;
    int         priority = 0;
    std::string group     = "prefix";   // "prefix" | "suffix"
    std::string open_tag  = "";         // kosong → default_open_tag
    std::string close_tag = "";
};

struct InjectionResult {
    std::string              final_user_message;
    std::vector<std::string> applied_rules;
    std::vector<std::string> resolved_aliases;
    std::string              prefix_block;
    std::string              suffix_block;
    size_t                   total_chars = 0;
    bool                     enabled = false;
};

class InstructionInjector {
public:
    InstructionInjector();
    explicit InstructionInjector(InjectionConfig config);

    void set_config(const InjectionConfig& cfg) { config_ = cfg; }
    const InjectionConfig& config() const { return config_; }
    void set_enabled(bool v) { config_.enabled = v; }

    // Akses & berbagi registry alias variabel (misal untuk teks panjang / protokol LLM)
    void set_aliases(VariableAliasRegistry::Ptr registry);
    VariableAliasRegistry&       aliases()       { return *aliases_; }
    const VariableAliasRegistry& aliases() const { return *aliases_; }

    // Shortcut pendaftaran alias langsung pada injector
    void register_alias(std::string name,
                        std::string value,
                        bool expand_nested = true,
                        std::string description = "");
    void register_state_alias(std::string name,
                              std::string state_key,
                              std::string default_value = "",
                              std::string description = "");
    void register_dynamic_alias(std::string name,
                                VariableAliasRegistry::DynamicProvider provider,
                                std::string default_value = "",
                                std::string description = "");

    void register_rule(InjectionRule rule);

    // Daftarkan rule berbasis template string yang mendukung {alias} & {state.key}
    void register_template_rule(std::string name,
                                std::function<bool(const SystemState&)> condition,
                                std::string instruction_template,
                                int priority = 0,
                                std::string group = "prefix",
                                std::string open_tag = "",
                                std::string close_tag = "");

    void unregister_rule(const std::string& name);
    void clear_rules();
    size_t rule_count() const { return rules_.size(); }
    bool has_rule(const std::string& name) const;

    std::string     resolve_template(const std::string& tpl, const SystemState& state) const;
    std::string     inject(const std::string& user_input, const SystemState& state) const;
    InjectionResult inject_detailed(const std::string& user_input, const SystemState& state) const;
    std::string     build_instructions(const SystemState& state) const;

private:
    InjectionConfig            config_;
    std::vector<InjectionRule> rules_;
    VariableAliasRegistry::Ptr aliases_;

    void sort_rules();
    std::string wrap(const std::string& raw, const InjectionRule& rule) const;
    std::string apply_template(const std::string& prefix,
                               const std::string& suffix,
                               const std::string& user_input,
                               const SystemState& state,
                               std::vector<std::string>* resolved_aliases_out) const;
};

} // namespace simulacrum::intent