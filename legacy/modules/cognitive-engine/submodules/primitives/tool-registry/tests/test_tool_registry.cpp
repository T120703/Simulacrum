#include "cognitive/tool_registry/tool_registry.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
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

    registry.register_tool({
        "root_op", "Privileged action", "<arg>", ToolRiskTier::Privileged, 128,
        [](const std::string&, const std::string&) -> ToolResult { return {true, "ok", "", false}; }
    });
    policy.allow_side_effect_auto = true;
    require(registry.requires_approval("root_op", policy), "Privileged selalu memerlukan approval");
    require(std::string(tool_risk_tier_name(ToolRiskTier::Privileged)) == "privileged",
            "Privileged tier name");

    auto result = registry.execute("exec_cmd", "test", ".", policy);
    require(result.ok && result.truncated, "output panjang terpotong");
    require(!registry.render_tools_prompt().empty(), "render_tools_prompt non-empty");
}

void test_registration_and_pointer_stability() {
    ToolRegistry registry;
    auto handler = [](const std::string&, const std::string&) -> ToolResult {
        return {true, "ok", "", false};
    };
    require(registry.register_tool({"dynamic", "first", "", ToolRiskTier::ReadOnly, 10, handler}),
            "initial registration");
    const ToolSpec* stable = registry.find("dynamic");
    require(stable && stable->description == "first", "find returns original spec");
    require(!registry.register_tool_if_absent({"dynamic", "collision", "", ToolRiskTier::ReadOnly, 10, handler}),
            "register_tool_if_absent rejects collision");
    require(registry.register_tool({"dynamic", "replacement", "", ToolRiskTier::ReadOnly, 10, handler}),
            "register replaces current spec");
    require(stable->description == "first", "old find pointer stays valid after replacement");
    const auto current = registry.get_spec("dynamic");
    require(current && current->description == "replacement", "get_spec returns current value copy");
    require(registry.unregister_tool("dynamic"), "unregister removes active spec");
    require(stable->description == "first", "old find pointer stays valid after unregister");
    require(!registry.find("dynamic"), "unregistered spec no longer discoverable");
}

void test_concurrent_registry_access() {
    ToolRegistry registry;
    registry.register_builtin_workspace_tools();
    const ToolSpec* stable_builtin = registry.find("fs_read");
    require(stable_builtin != nullptr, "stable builtin pointer acquired");

    std::atomic<bool> stop{false};
    std::atomic<bool> failed{false};
    std::atomic<size_t> executions{0};
    auto handler = [](const std::string&, const std::string&) -> ToolResult {
        return {true, "ok", "", false};
    };

    registry.register_tool({"reentrant", "Reentrant", "", ToolRiskTier::ReadOnly, 64,
        [&](const std::string&, const std::string&) -> ToolResult {
            (void)registry.list_specs();
            return {true, "ok", "", false};
        }});
    require(registry.execute("reentrant", "", ".").ok,
            "handler can call registry without lock deadlock");

    std::thread writer([&] {
        for (int i = 0; i < 600; ++i) {
            const std::string name = "dynamic." + std::to_string(i % 8);
            registry.register_tool({name, "dynamic", "", ToolRiskTier::ReadOnly, 64, handler});
            if ((i % 2) == 0) registry.unregister_tool(name);
            registry.register_tool_if_absent({name, "dynamic-if-absent", "", ToolRiskTier::Privileged, 64, handler});
        }
    });
    std::thread reader([&] {
        while (!stop.load(std::memory_order_acquire)) {
            const auto* spec = registry.find("dynamic.0");
            if (spec && spec->name != "dynamic.0") failed.store(true, std::memory_order_release);
            (void)registry.get_spec("dynamic.1");
            (void)registry.list_specs();
            (void)registry.requires_approval("dynamic.2", {});
            (void)registry.render_tools_prompt();
            if (registry.execute("dynamic.3", "", ".").ok)
                executions.fetch_add(1, std::memory_order_relaxed);
        }
    });
    writer.join();
    stop.store(true, std::memory_order_release);
    reader.join();

    require(!failed.load(std::memory_order_acquire), "concurrent lookup remains coherent");
    require(stable_builtin->name == "fs_read", "find pointer stable across registry churn");
    require(executions.load(std::memory_order_relaxed) > 0, "concurrent execution exercised");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"Sandbox path traversal & built-in fs_* tools", test_sandbox_and_builtin_tools},
        {"ToolRiskTier policy & UTF-8 safe truncation", test_risk_tiers_and_utf8_truncation},
        {"Registration APIs and find pointer stability", test_registration_and_pointer_stability},
        {"Concurrent register/unregister/read/execute", test_concurrent_registry_access},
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
