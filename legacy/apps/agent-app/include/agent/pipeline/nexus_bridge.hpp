#pragma once

#include "chat-interface/generation_controller.hpp"
#include "chat-interface/stats_formatter.hpp"
#include "cognitive/tool_registry/tool_registry.hpp"
#include "nexus/nexus.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::agent {

class NexusToolBridge {
public:
    using LogFn = std::function<void(const std::string&)>;

    NexusToolBridge(nexus::NexusHub* hub,
                    cognitive::ToolRegistry* registry,
                    LogFn log_fn = nullptr);
    ~NexusToolBridge();

    NexusToolBridge(const NexusToolBridge&) = delete;
    NexusToolBridge& operator=(const NexusToolBridge&) = delete;

    static cognitive::ToolRiskTier map_risk_tier(nexus::RiskTier tier) noexcept;
    static std::string make_qualified_tool_name(const std::string& endpoint_id,
                                                const std::string& tool_name);

    void on_endpoint_lifecycle(const nexus::EndpointCapabilities& caps, bool attached);
    void detach_all();
    std::vector<std::string> registered_tools_for(const std::string& endpoint_id) const;

private:
    nexus::NexusHub* hub_ = nullptr;
    cognitive::ToolRegistry* registry_ = nullptr;
    LogFn log_fn_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::vector<std::string>> owned_by_endpoint_;
};

class NexusTurnDispatcher {
public:
    using TurnExecutorFn = std::function<std::string(
        const std::string& user_input,
        ui::InferenceStats& out_stats,
        const ui::GenerationCallbacks& callbacks)>;
    using IdleTaskFn = std::function<void()>;

    NexusTurnDispatcher(nexus::NexusHub* hub,
                        TurnExecutorFn executor,
                        size_t max_queue_depth = 16);
    ~NexusTurnDispatcher();

    NexusTurnDispatcher(const NexusTurnDispatcher&) = delete;
    NexusTurnDispatcher& operator=(const NexusTurnDispatcher&) = delete;

    void start();
    void stop();
    bool is_running() const noexcept;

    std::string submit_sync(const std::string& user_input,
                            ui::InferenceStats& out_stats,
                            const ui::GenerationCallbacks& callbacks,
                            const std::string& session_id = "",
                            const std::string& source_endpoint = "tui.chat_cli",
                            const std::string& correlation_id = "");
    nexus::Result<void> enqueue_envelope(const nexus::IoEnvelope& envelope);
    bool try_enqueue_idle_task(IdleTaskFn task);
    void cancel_correlation(const std::string& correlation_id);
    size_t pending_count() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::agent
