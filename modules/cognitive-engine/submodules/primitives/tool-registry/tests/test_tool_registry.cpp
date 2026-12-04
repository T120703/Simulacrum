#include "cognitive/tool_registry/tool_registry.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::cognitive;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("cognitive-tool-reg-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_sandbox_and_builtin_tools() {
    TempDir tmp;
    {
        std::ofstream file(tmp.path / "notes.txt");
        file << "satu\nERROR: test\ntiga\n";
    }

    ToolRegistry registry;
    registry.register_builtin_workspace_tools();
    ToolPolicy policy;

    require(!registry.execute("fs_read", "../../etc/passwd | 1 | 5", tmp.path.string(), policy).ok,
            "path traversal ditolak");
    require(!registry.execute("fs_list", "", "", policy).ok,
            "workspace_root kosong ditolak");

    auto listed = registry.execute("fs_list", "", tmp.path.string(), policy);
    require(listed.ok && listed.output.find("notes.txt") != std::string::npos,
            "fs_list menemukan notes.txt");

    auto read = registry.execute("fs_read", "notes.txt | 2 | 1", tmp.path.string(), policy);
    require(read.ok && read.output.find("ERROR: test") != std::string::npos,
            "fs_read baris 2");

    auto grep = registry.execute("fs_grep", "ERROR", tmp.path.string(), policy);
    require(grep.ok && grep.output.find("notes.txt:2:") != std::string::npos,
            "fs_grep menemukan kecocokan");

    auto write = registry.execute("fs_write", "sub/out.txt | halo dunia", tmp.path.string(), policy);
    require(write.ok && std::filesystem::is_regular_file(tmp.path / "sub/out.txt"),
            "fs_write membuat file");
}

void test_risk_tiers_and_utf8_truncation() {
    ToolRegistry registry;
    registry.register_builtin_workspace_tools();
    registry.register_tool({
        "exec_cmd", "Run command", "<cmd>", ToolRiskTier::SideEffectExec, 10,
        [](const std::string&, const std::string&) -> ToolResult {
            return {true, "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC", "", false};
        }
    });

    ToolPolicy policy;
    require(!registry.requires_approval("fs_read", policy), "ReadOnly tidak butuh approval");
    require(registry.requires_approval("fs_write", policy), "WorkspaceWrite butuh approval");
    require(registry.requires_approval("exec_cmd", policy), "SideEffectExec butuh approval");

    policy.allow_workspace_write_auto = true;
    require(!registry.requires_approval("fs_write", policy), "WorkspaceWrite auto jika diizinkan");

    auto result = registry.execute("exec_cmd", "test", ".", policy);
    require(result.ok && result.truncated, "output panjang terpotong");
    require(!registry.render_tools_prompt().empty(), "render_tools_prompt non-empty");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"Sandbox path traversal & built-in fs_* tools", test_sandbox_and_builtin_tools},
        {"ToolRiskTier policy & UTF-8 safe truncation", test_risk_tiers_and_utf8_truncation},
    };

    int failed = 0;
    for (const auto& [name, function] : suite) {
        try {
            function();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& error) {
            std::cout << "[FAIL] " << name << " -> " << error.what() << "\n";
            ++failed;
        }
    }
    return failed == 0 ? 0 : 1;
}
