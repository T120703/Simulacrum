#pragma once
#include "intent-recognizer/intent_types.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// VARIABLE ALIAS REGISTRY
//
// Memetakan nama alias singkat ke:
//   1. Teks panjang / template multi-baris (Static)
//   2. Key pada SystemState dengan nilai fallback opsional (State)
//   3. Provider C++ dinamis (Dynamic)
//
// Sintaks placeholder dalam template:
//   {nama_alias}             -> ekspansi alias
//   {nama_alias|fallback}    -> ekspansi alias, atau fallback bila kosong/tidak ada
//   {state.kunci}            -> ambil nilai dari SystemState
//   {state.kunci|fallback}   -> ambil nilai dari SystemState, atau fallback bila kosong
//   {{ dan }}                -> literal '{' dan '}' (escape)
//
// Braces milik kode/JSON (misal {"role": "{actor}"}) tetap aman karena nama
// placeholder hanya menerima karakter [A-Za-z0-9_.-].
// =============================================================================

enum class AliasKind { Static, State, Dynamic };

struct AliasDefinition {
    AliasKind   kind = AliasKind::Static;
    std::string name;
    std::string value;          // Static: isi teks panjang; State: key di SystemState
    std::string default_value;  // Nilai fallback bila hasil kosong
    bool        expand_nested = true; // Static: apakah placeholder di dalamnya ikut di-expand
    std::string description;
    std::function<std::string(const SystemState&)> provider; // Khusus Dynamic
};

struct AliasResolveResult {
    std::string              text;
    std::vector<std::string> resolved_aliases;
    std::vector<std::string> unresolved_tokens;
    bool                     cycle_detected = false;
    bool                     depth_exceeded = false;
};

class VariableAliasRegistry {
public:
    using Ptr      = std::shared_ptr<VariableAliasRegistry>;
    using ConstPtr = std::shared_ptr<const VariableAliasRegistry>;
    using DynamicProvider = std::function<std::string(const SystemState&)>;

    VariableAliasRegistry() = default;

    // Daftarkan alias teks panjang / template statis.
    void register_alias(std::string name,
                        std::string value,
                        bool expand_nested = true,
                        std::string description = "");

    // Daftarkan alias yang menunjuk ke key SystemState.
    void register_state_alias(std::string name,
                              std::string state_key,
                              std::string default_value = "",
                              std::string description = "");

    // Daftarkan alias yang dihitung dinamis saat injeksi.
    void register_dynamic_alias(std::string name,
                                DynamicProvider provider,
                                std::string default_value = "",
                                std::string description = "");

    void register_definition(AliasDefinition def);
    void unregister_alias(const std::string& name);
    void clear();

    bool   has_alias(const std::string& name) const;
    size_t size() const;
    std::vector<std::string> list_names() const;

    // Ekspansi template memakai alias terdaftar + SystemState.
    std::string        resolve(const std::string& tpl,
                               const SystemState& state,
                               size_t max_depth = 8) const;
    AliasResolveResult resolve_detailed(const std::string& tpl,
                                        const SystemState& state,
                                        size_t max_depth = 8) const;

    // Muat definisi alias dari JSON (menggabungkan/overwrite berdasarkan nama).
    // Format JSON yang didukung:
    //   {
    //     "aliases": {
    //       "debug_protocol": ["Baris 1", "Baris 2"],
    //       "short_note": "Teks tunggal",
    //       "actor": { "state_key": "rag.role_filter", "default": "any" },
    //       "raw_code": { "value": "if (x) { return 1; }", "expand": false }
    //     }
    //   }
    void load_from_json_string(const std::string& json_text);
    void load_from_json_file(const std::string& path);

private:
    mutable std::shared_mutex rw_mutex_;
    std::unordered_map<std::string, AliasDefinition> aliases_;

    bool find_copy(const std::string& name, AliasDefinition& out) const;
    std::string resolve_impl(const std::string& tpl,
                             const SystemState& state,
                             size_t depth,
                             size_t max_depth,
                             std::vector<std::string>& active_stack,
                             AliasResolveResult& report) const;
};

} // namespace simulacrum::intent