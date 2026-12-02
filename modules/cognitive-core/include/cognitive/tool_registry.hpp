#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

enum class ToolRiskTier : uint8_t {
    ReadOnly       = 0, // Tier 0: baca/cari (auto-execute)
    WorkspaceWrite = 1, // Tier 1: tulis hanya di dalam workspace_root
    SideEffectExec = 2  // Tier 2: eksekusi shell / aksi berisiko (butuh approval)
};

inline const char* tool_risk_tier_name(ToolRiskTier t) {
    switch (t) {
        case ToolRiskTier::ReadOnly:       return "read_only";
        case ToolRiskTier::WorkspaceWrite: return "workspace_write";
        case ToolRiskTier::SideEffectExec: return "side_effect_exec";
    }
    return "side_effect_exec";
}

struct ToolPolicy {
    bool   allow_workspace_write_auto = false; // default aman: Tier 1 butuh approval kecuali diaktifkan
    bool   allow_side_effect_auto     = false; // default aman: Tier 2 selalu butuh approval
    size_t default_max_output_chars   = 1500;  // jaga agar observasi tidak meledakkan n_ctx kecil
};

struct ToolResult {
    bool        ok        = false;
    std::string output;
    std::string error;
    bool        truncated = false;
};

using ToolHandler = std::function<ToolResult(const std::string& args_raw,
                                             const std::string& workspace_root)>;

struct ToolSpec {
    std::string  name;
    std::string  description;
    std::string  args_hint;
    ToolRiskTier risk_tier        = ToolRiskTier::ReadOnly;
    size_t       max_output_chars = 0; // 0 = pakai ToolPolicy::default_max_output_chars
    ToolHandler  handler;
};

// Registry tool berjenjang risiko + built-in workspace tools yang aman terhadap path traversal.
class ToolRegistry {
public:
    bool register_tool(ToolSpec spec);
    bool unregister_tool(const std::string& name);

    const ToolSpec*       find(const std::string& name) const;
    std::vector<ToolSpec> list_specs() const;

    bool requires_approval(const std::string& name, const ToolPolicy& policy) const;

    ToolResult execute(const std::string& name,
                       const std::string& args_raw,
                       const std::string& workspace_root,
                       const ToolPolicy& policy = {}) const;

    // Daftarkan paket tool workspace aman bawaan: fs_list, fs_read, fs_grep (Tier 0), fs_write (Tier 1)
    void register_builtin_workspace_tools();

    // Render daftar tool ringkas untuk system prompt lam-worker
    std::string render_tools_prompt() const;

    // Utilitas sandbox: pastikan path berada di dalam workspace_root (tolak path traversal ..)
    static bool resolve_sandboxed_path(const std::string& workspace_root,
                                       const std::string& rel_or_abs,
                                       std::string& canonical_out,
                                       std::string& error_out);

private:
    std::unordered_map<std::string, ToolSpec> tools_;
};

} // namespace simulacrum::cognitive
