#pragma once

#include "nexus/clock/clock.hpp"
#include "nexus/clock/timer_scheduler.hpp"
#include "nexus/protocol/capabilities.hpp"
#include "nexus/protocol/envelope.hpp"
#include "nexus/protocol/status.hpp"
#include "nexus/runtime/manifest.hpp"
#include "nexus/transport/transport.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::nexus {

struct PolicyDecision {
    bool allowed = true;
    bool requires_approval = false;
    std::string reason;
};

using PolicyHook = std::function<PolicyDecision(const EndpointCapabilities&, const IoEnvelope&)>;
using RouteHandler = std::function<void(const IoEnvelope&)>;
using EndpointLifecycleCb = std::function<void(const EndpointCapabilities&, bool attached)>;
using SubscriptionId = uint64_t;

struct QualifiedTool {
    std::string endpoint_id;
    ToolDescriptor tool;
};

struct NexusStats {
    size_t connected_endpoints = 0;
    size_t active_timers = 0;
    uint64_t messages_routed = 0;
    uint64_t messages_dropped = 0;
    uint64_t clock_events_sent = 0;
};

class NexusHub {
public:
    explicit NexusHub(IClock::Ptr clock = nullptr);
    ~NexusHub();

    NexusHub(const NexusHub&) = delete;
    NexusHub& operator=(const NexusHub&) = delete;

    Result<void> start(const NexusHubConfig& cfg = {});
    void stop();
    bool is_running() const noexcept;

    IClock::Ptr clock() const noexcept;
    TimerScheduler& scheduler() noexcept;
    void notify_activity(const std::string& session_id = "");

    Result<void> attach_in_process(const EndpointCapabilities& caps,
                                   ITransport::Ptr host_side_transport);
    Result<void> attach_manifest(const EndpointManifest& manifest);
    Result<void> detach_endpoint(const std::string& endpoint_id);
    Result<size_t> reload_manifests();

    std::vector<EndpointCapabilities> list_endpoints() const;
    std::optional<EndpointCapabilities> get_endpoint(const std::string& endpoint_id) const;
    std::vector<QualifiedTool> list_all_tools() const;

    Result<void> publish(IoEnvelope envelope);
    Result<IoEnvelope> request(IoEnvelope req, int64_t timeout_ms = 0);
    Result<Json> call_tool(const std::string& endpoint_id,
                           const std::string& tool_name,
                           const Json& arguments,
                           int64_t timeout_ms = 0);

    SubscriptionId subscribe(const std::string& method_pattern, RouteHandler handler);
    void unsubscribe(SubscriptionId id);

    std::shared_ptr<std::atomic<bool>> register_cancellable(const std::string& correlation_id);
    void unregister_cancellable(const std::string& correlation_id);
    Result<void> cancel(const std::string& correlation_id, const std::string& reason = "");

    void set_policy_hook(PolicyHook hook);
    void set_endpoint_lifecycle_callback(EndpointLifecycleCb cb);
    NexusStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::nexus
