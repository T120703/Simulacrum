#include "nexus/mcp/mcp_bridge.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <string>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace simulacrum::nexus {
namespace {
Json envelope_json(const IoEnvelope& envelope) {
    if (const auto* value = std::get_if<Json>(&envelope.payload); value && value->is_object()) return *value;
    return Json::object();
}

IoEnvelope request(std::string method, Json params, std::string id) {
    IoEnvelope envelope;
    envelope.id = std::move(id);
    envelope.kind = MessageKind::Request;
    envelope.modality = Modality::Json;
    envelope.method = std::move(method);
    envelope.payload = std::move(params);
    return envelope;
}

IoEnvelope notification(std::string method, Json params = Json::object()) {
    IoEnvelope envelope;
    envelope.kind = MessageKind::Notification;
    envelope.modality = Modality::Json;
    envelope.method = std::move(method);
    envelope.payload = std::move(params);
    return envelope;
}
}

struct McpClientBridge::Impl {
    struct Pending {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        Result<IoEnvelope> result;
    };

    ITransport::Ptr transport;
    McpClientConfig config;
    mutable std::mutex mutex;
    std::unordered_map<std::string, std::shared_ptr<Pending>> pending;
    EndpointCapabilities caps;
    NotificationHandler handler;
    std::atomic<bool> connected{false};
    std::atomic<uint64_t> next_id{1};

    Impl(ITransport::Ptr t, McpClientConfig c) : transport(std::move(t)), config(std::move(c)) {}

    void fail_all(NexusStatus status, const std::string& message) {
        std::unordered_map<std::string, std::shared_ptr<Pending>> waiting;
        {
            std::lock_guard<std::mutex> lock(mutex);
            waiting.swap(pending);
            connected = false;
        }
        for (auto& item : waiting) {
            auto& p = item.second;
            {
                std::lock_guard<std::mutex> lock(p->mutex);
                p->result = Result<IoEnvelope>::failure(status, message);
                p->done = true;
            }
            p->cv.notify_all();
        }
    }

    void receive(IoEnvelope&& envelope) {
        if (envelope.kind == MessageKind::Response) {
            const auto key = !envelope.correlation_id.empty()
                ? envelope.correlation_id : envelope.id;
            std::shared_ptr<Pending> p;
            {
                std::lock_guard<std::mutex> lock(mutex);
                const auto it = pending.find(key);
                if (it != pending.end()) {
                    p = it->second;
                    pending.erase(it);
                }
            }
            if (p) {
                {
                    std::lock_guard<std::mutex> lock(p->mutex);
                    p->result = Result<IoEnvelope>::success(std::move(envelope));
                    p->done = true;
                }
                p->cv.notify_all();
            }
            return;
        }
        if (envelope.kind == MessageKind::Request && envelope.method == "roots/list") {
            Json roots = Json::array();
            for (const auto& uri : config.root_uris) roots.push_back({{"uri", uri}, {"name", uri}});
            IoEnvelope response;
            response.kind = MessageKind::Response;
            response.correlation_id = envelope.id;
            response.modality = Modality::Json;
            response.payload = Json{{"roots", std::move(roots)}};
            transport->send(std::move(response));
            return;
        }
        if (envelope.kind == MessageKind::Request && envelope.method == "ping") {
            IoEnvelope response;
            response.kind = MessageKind::Response;
            response.correlation_id = envelope.id;
            response.modality = Modality::Json;
            response.payload = Json::object();
            transport->send(std::move(response));
            return;
        }
        if (envelope.kind == MessageKind::Request) {
            IoEnvelope response;
            response.kind = MessageKind::Response;
            response.correlation_id = envelope.id;
            response.modality = Modality::Json;
            response.error = IoError{-32601, "Method not found: " + envelope.method, Json::object()};
            transport->send(std::move(response));
            return;
        }
        NotificationHandler callback;
        std::string source;
        {
            std::lock_guard<std::mutex> lock(mutex);
            callback = handler;
            source = !caps.endpoint_id.empty() ? caps.endpoint_id : config.endpoint_id;
        }
        if (callback) {
            envelope.source_endpoint = std::move(source);
            callback(std::move(envelope));
        }
    }

    Result<IoEnvelope> call(const std::string& method, Json params, int64_t timeout) {
        if (!connected.load()) return Result<IoEnvelope>::failure(NexusStatus::NotConnected);
        const auto id = std::to_string(next_id.fetch_add(1));
        auto p = std::make_shared<Pending>();
        {
            std::lock_guard<std::mutex> lock(mutex);
            pending.emplace(id, p);
        }
        auto outgoing = request(method, std::move(params), id);
        auto sent = transport->send(std::move(outgoing));
        if (!sent) {
            std::lock_guard<std::mutex> lock(mutex);
            pending.erase(id);
            return Result<IoEnvelope>::failure(sent.status, sent.error_message);
        }
        const auto duration = timeout > 0 ? timeout :
            (config.request_timeout_ms > 0 ? config.request_timeout_ms : 15000);
        std::unique_lock<std::mutex> lock(p->mutex);
        if (!p->cv.wait_for(lock, std::chrono::milliseconds(duration), [&] { return p->done; })) {
            lock.unlock();
            std::lock_guard<std::mutex> guard(mutex);
            pending.erase(id);
            return Result<IoEnvelope>::failure(NexusStatus::Timeout, "MCP request timed out");
        }
        return p->result;
    }
};

McpClientBridge::McpClientBridge(ITransport::Ptr t, McpClientConfig c)
    : impl_(new Impl(std::move(t), std::move(c))) {}
McpClientBridge::~McpClientBridge() { disconnect(); }

Result<EndpointCapabilities> McpClientBridge::connect_and_discover() {
    if (!impl_->transport) return Result<EndpointCapabilities>::failure(NexusStatus::InvalidArgument);
    impl_->transport->set_receive_handler([this](IoEnvelope&& e) { impl_->receive(std::move(e)); });
    impl_->transport->set_state_handler([this](TransportState state, const std::string&) {
        if (state == TransportState::Closed || state == TransportState::Failed)
            impl_->fail_all(state == TransportState::Failed ? NexusStatus::TransportError : NexusStatus::Closed,
                            "MCP transport closed");
    });
    if (impl_->transport->state() != TransportState::Connected) {
        auto opened = impl_->transport->open();
        if (!opened) return Result<EndpointCapabilities>::failure(opened.status, opened.error_message);
    }
    impl_->connected = true;
    auto init = impl_->call("initialize", Json{{"protocolVersion", "2024-11-05"},
        {"clientInfo", {{"name", impl_->config.client_name}, {"version", impl_->config.client_version}}},
        {"capabilities", {{"roots", {{"listChanged", false}}}}}}, 0);
    if (!init) {
        disconnect();
        return Result<EndpointCapabilities>::failure(init.status, init.error_message);
    }
    if (init.value.error) {
        const auto message = init.value.error->message;
        disconnect();
        return Result<EndpointCapabilities>::failure(NexusStatus::ProtocolError,
            "MCP initialize error: " + message);
    }
    const auto init_body = envelope_json(init.value);
    const auto server_caps = init_body.value("capabilities", Json::object());
    auto initialized = impl_->transport->send(notification("notifications/initialized"));
    if (!initialized) {
        disconnect();
        return Result<EndpointCapabilities>::failure(initialized.status, initialized.error_message);
    }
    EndpointCapabilities caps;
    const auto server = init_body.value("serverInfo", Json::object());
    caps.endpoint_id = impl_->config.endpoint_id.empty()
        ? server.value("name", std::string("mcp.server")) : impl_->config.endpoint_id;
    caps.display_name = server.value("name", std::string("mcp.server"));
    caps.protocol_version = init_body.value("protocolVersion", std::string("2024-11-05"));
    caps.roles = {EndpointRole::McpServer, EndpointRole::ToolProvider};
    caps.input_modalities = {Modality::Json, Modality::Tool, Modality::Resource};
    caps.output_modalities = {Modality::Json, Modality::Text, Modality::Resource};
    caps.supports_proactive_push = true;
    if (server_caps.contains("tools")) {
        auto tools = impl_->call(methods::kToolsList, Json::object(), 0);
        if (!tools) {
            disconnect();
            return Result<EndpointCapabilities>::failure(tools.status, tools.error_message);
        }
        if (tools.value.error) {
            const auto message = tools.value.error->message;
            disconnect();
            return Result<EndpointCapabilities>::failure(NexusStatus::ProtocolError,
                "MCP tools/list error: " + message);
        }
        for (const auto& item : envelope_json(tools.value).value("tools", Json::array())) {
            ToolDescriptor d;
            d.name = item.value("name", "");
            if (d.name.empty()) continue;
            d.description = item.value("description", "");
            d.input_schema = item.value("inputSchema", Json::object());
            d.risk_tier = impl_->config.default_risk_tier;
            caps.tools.push_back(std::move(d));
        }
    }
    if (server_caps.contains("resources")) {
        const auto resource_caps = server_caps.value("resources", Json::object());
        auto resources = impl_->call(methods::kResourcesList, Json::object(), 0);
        if (!resources) {
            disconnect();
            return Result<EndpointCapabilities>::failure(resources.status, resources.error_message);
        }
        if (resources.value.error) {
            const auto message = resources.value.error->message;
            disconnect();
            return Result<EndpointCapabilities>::failure(NexusStatus::ProtocolError,
                "MCP resources/list error: " + message);
        }
        for (const auto& item : envelope_json(resources.value).value("resources", Json::array())) {
            ResourceDescriptor d;
            d.uri = item.value("uri", ""); d.name = item.value("name", "");
            d.description = item.value("description", ""); d.mime_type = item.value("mimeType", "");
            d.subscribable = resource_caps.value("subscribe", false);
            if (d.uri.empty()) continue;
            caps.resources.push_back(std::move(d));
        }
    }
    if (server_caps.contains("prompts")) {
        auto prompts = impl_->call("prompts/list", Json::object(), 0);
        if (!prompts) {
            disconnect();
            return Result<EndpointCapabilities>::failure(prompts.status, prompts.error_message);
        }
        if (prompts.value.error) {
            const auto message = prompts.value.error->message;
            disconnect();
            return Result<EndpointCapabilities>::failure(NexusStatus::ProtocolError,
                "MCP prompts/list error: " + message);
        }
        for (const auto& item : envelope_json(prompts.value).value("prompts", Json::array())) {
            PromptDescriptor d;
            d.name = item.value("name", "");
            d.description = item.value("description", "");
            d.arguments_schema = item.value("arguments", Json::array());
            if (!d.name.empty()) caps.prompts.push_back(std::move(d));
        }
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->caps = caps;
    }
    return Result<EndpointCapabilities>::success(std::move(caps));
}

void McpClientBridge::disconnect() {
    if (!impl_) return;
    impl_->fail_all(NexusStatus::Closed, "MCP client disconnected");
    if (impl_->transport) {
        impl_->transport->set_receive_handler(nullptr);
        impl_->transport->set_state_handler(nullptr);
        impl_->transport->close();
    }
}
bool McpClientBridge::is_connected() const noexcept { return impl_->connected.load(); }
EndpointCapabilities McpClientBridge::capabilities() const {
    std::lock_guard<std::mutex> lock(impl_->mutex); return impl_->caps;
}
Result<Json> McpClientBridge::call_tool(const std::string& name, const Json& arguments, int64_t timeout) {
    if (name.empty()) return Result<Json>::failure(NexusStatus::InvalidArgument, "tool name is empty");
    auto result = impl_->call(methods::kToolsCall, Json{{"name", name}, {"arguments", arguments}}, timeout);
    if (!result) return Result<Json>::failure(result.status, result.error_message);
    if (result.value.error) {
        return Result<Json>::failure(NexusStatus::ProtocolError,
            "MCP tools/call error (" + std::to_string(result.value.error->code) + "): " +
            result.value.error->message);
    }
    return Result<Json>::success(envelope_json(result.value));
}
Result<IoEnvelope> McpClientBridge::read_resource(const std::string& uri, int64_t timeout) {
    if (uri.empty()) return Result<IoEnvelope>::failure(NexusStatus::InvalidArgument, "resource URI is empty");
    auto result = impl_->call(methods::kResourcesRead, Json{{"uri", uri}}, timeout);
    if (result && result.value.error) {
        return Result<IoEnvelope>::failure(NexusStatus::ProtocolError,
            "MCP resources/read error: " + result.value.error->message);
    }
    if (result) {
        result.value.source_endpoint = impl_->caps.endpoint_id;
        result.value.modality = Modality::Resource;
        result.value.method = methods::kResourcesRead;
    }
    return result;
}
Result<void> McpClientBridge::subscribe_resource(const std::string& uri, int64_t timeout) {
    if (uri.empty()) return Result<void>::failure(NexusStatus::InvalidArgument, "resource URI is empty");
    auto result = impl_->call(methods::kResourcesSubscribe, Json{{"uri", uri}}, timeout);
    if (result && result.value.error) {
        return Result<void>::failure(NexusStatus::ProtocolError,
            "MCP resources/subscribe error: " + result.value.error->message);
    }
    return result ? Result<void>::success() : Result<void>::failure(result.status, result.error_message);
}
void McpClientBridge::set_notification_handler(NotificationHandler handler) {
    std::lock_guard<std::mutex> lock(impl_->mutex); impl_->handler = std::move(handler);
}
} // namespace simulacrum::nexus
