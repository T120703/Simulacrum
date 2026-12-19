#pragma once

#include "nexus/protocol/capabilities.hpp"
#include "nexus/protocol/envelope.hpp"
#include "nexus/protocol/status.hpp"
#include "nexus/transport/transport.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::nexus {

struct McpClientConfig {
    std::string endpoint_id;
    std::string client_name = "simulacrum-nexus";
    std::string client_version = "1.0.0";
    int64_t request_timeout_ms = 15000;
    RiskTier default_risk_tier = RiskTier::ReadOnly;
    std::vector<std::string> root_uris;
};

class McpClientBridge {
public:
    using NotificationHandler = std::function<void(IoEnvelope&&)>;

    McpClientBridge(ITransport::Ptr transport, McpClientConfig config = {});
    ~McpClientBridge();
    McpClientBridge(const McpClientBridge&) = delete;
    McpClientBridge& operator=(const McpClientBridge&) = delete;

    Result<EndpointCapabilities> connect_and_discover();
    void disconnect();
    bool is_connected() const noexcept;
    EndpointCapabilities capabilities() const;
    Result<Json> call_tool(const std::string& name, const Json& arguments,
                           int64_t timeout_ms = 0);
    Result<IoEnvelope> read_resource(const std::string& uri,
                                     int64_t timeout_ms = 0);
    Result<void> subscribe_resource(const std::string& uri,
                                    int64_t timeout_ms = 0);
    void set_notification_handler(NotificationHandler handler);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct McpServerConfig {
    std::string server_name = "simulacrum";
    std::string server_version = "1.0.0";
    bool expose_tools = true;
    bool expose_resources = true;
};

class McpServerBridge {
public:
    using ToolListFn = std::function<std::vector<ToolDescriptor>()>;
    using ToolCallFn = std::function<Result<Json>(const std::string&, const Json&)>;
    using ResourceListFn = std::function<std::vector<ResourceDescriptor>()>;
    using ResourceReadFn = std::function<Result<IoEnvelope>(const std::string&)>;

    McpServerBridge(ITransport::Ptr transport, McpServerConfig config = {});
    ~McpServerBridge();
    McpServerBridge(const McpServerBridge&) = delete;
    McpServerBridge& operator=(const McpServerBridge&) = delete;

    void set_tool_handlers(ToolListFn list, ToolCallFn call);
    void set_resource_handlers(ResourceListFn list, ResourceReadFn read);
    Result<void> start();
    void stop();
    bool is_running() const noexcept;
    Result<void> notify_resource_updated(const std::string& uri);
    Result<void> notify_tools_changed();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::nexus
