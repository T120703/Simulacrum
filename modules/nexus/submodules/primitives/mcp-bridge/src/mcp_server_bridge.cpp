#include "nexus/mcp/mcp_bridge.hpp"

#include <atomic>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace simulacrum::nexus {
namespace {
Json payload_json(const IoEnvelope& e) {
    if (const auto* value = std::get_if<Json>(&e.payload)) return *value;
    return Json::object();
}
IoEnvelope response(const IoEnvelope& request, Json body) {
    IoEnvelope e;
    e.kind = MessageKind::Response;
    e.correlation_id = request.id;
    e.modality = Modality::Json;
    e.payload = std::move(body);
    return e;
}
IoEnvelope error_response(const IoEnvelope& request, int code, std::string message) {
    auto e = response(request, Json::object());
    e.error = IoError{code, std::move(message), Json::object()};
    return e;
}
}

struct McpServerBridge::Impl {
    ITransport::Ptr transport;
    McpServerConfig config;
    mutable std::mutex mutex;
    ToolListFn tool_list;
    ToolCallFn tool_call;
    ResourceListFn resource_list;
    ResourceReadFn resource_read;
    std::unordered_set<std::string> subscriptions;
    std::atomic<bool> running{false};
    std::atomic<bool> initialized{false};

    Impl(ITransport::Ptr t, McpServerConfig c) : transport(std::move(t)), config(std::move(c)) {}

    void receive(IoEnvelope&& request) {
        if (request.kind == MessageKind::Notification) {
            if (request.method == "notifications/initialized") initialized.store(true);
            return;
        }
        if (request.kind != MessageKind::Request) return;
        const auto params = payload_json(request);
        if (request.method == "initialize") {
            Json capabilities = Json::object();
            if (config.expose_tools) capabilities["tools"] = Json{{"listChanged", true}};
            if (config.expose_resources) capabilities["resources"] = Json{{"subscribe", true}, {"listChanged", true}};
            transport->send(response(request, Json{{"protocolVersion", "2024-11-05"},
                {"capabilities", std::move(capabilities)},
                {"serverInfo", {{"name", config.server_name}, {"version", config.server_version}}}}));
            return;
        }
        if (request.method == "ping") {
            transport->send(response(request, Json::object())); return;
        }
        if (request.method == methods::kToolsList) {
            ToolListFn callback;
            { std::lock_guard<std::mutex> lock(mutex); callback = tool_list; }
            Json items = Json::array();
            if (config.expose_tools && callback) for (const auto& tool : callback())
                items.push_back(Json{{"name", tool.name}, {"description", tool.description}, {"inputSchema", tool.input_schema}});
            transport->send(response(request, Json{{"tools", std::move(items)}})); return;
        }
        if (request.method == methods::kToolsCall) {
            ToolCallFn callback;
            { std::lock_guard<std::mutex> lock(mutex); callback = tool_call; }
            if (!config.expose_tools || !callback) { transport->send(error_response(request, -32601, "Tool calls unavailable")); return; }
            const auto name = params.value("name", std::string{});
            if (name.empty()) { transport->send(error_response(request, -32602, "Missing tool name")); return; }
            auto result = callback(name, params.value("arguments", Json::object()));
            if (!result) transport->send(error_response(request,
                result.status == NexusStatus::NotFound ? -32602 : -32000, result.error_message));
            else if (result.value.is_object() && result.value.contains("content") &&
                     result.value["content"].is_array()) {
                transport->send(response(request, std::move(result.value)));
            } else {
                const auto text = result.value.is_string()
                    ? result.value.get<std::string>() : result.value.dump();
                transport->send(response(request, Json{
                    {"content", Json::array({Json{{"type", "text"}, {"text", text}}})},
                    {"isError", false}}));
            }
            return;
        }
        if (request.method == methods::kResourcesList) {
            ResourceListFn callback;
            { std::lock_guard<std::mutex> lock(mutex); callback = resource_list; }
            Json items = Json::array();
            if (config.expose_resources && callback) for (const auto& resource : callback())
                items.push_back(Json{{"uri", resource.uri}, {"name", resource.name}, {"description", resource.description}, {"mimeType", resource.mime_type}});
            transport->send(response(request, Json{{"resources", std::move(items)}})); return;
        }
        if (request.method == methods::kResourcesRead) {
            ResourceReadFn callback;
            { std::lock_guard<std::mutex> lock(mutex); callback = resource_read; }
            if (!config.expose_resources || !callback) { transport->send(error_response(request, -32601, "Resource reads unavailable")); return; }
            const auto uri = params.value("uri", std::string{});
            if (uri.empty()) { transport->send(error_response(request, -32602, "Missing resource URI")); return; }
            auto result = callback(uri);
            if (!result) { transport->send(error_response(request,
                result.status == NexusStatus::NotFound ? -32002 : -32000, result.error_message)); return; }
            if (const auto* native = std::get_if<Json>(&result.value.payload);
                native && native->is_object() && native->contains("contents") &&
                (*native)["contents"].is_array()) {
                transport->send(response(request, *native));
                return;
            }
            Json contents = Json::array();
            std::string mime = result.value.metadata.value("mime_type", "text/plain");
            if (const auto* text = std::get_if<std::string>(&result.value.payload)) {
                contents.push_back({{"uri", uri}, {"mimeType", mime}, {"text", *text}});
            } else if (const auto* value = std::get_if<Json>(&result.value.payload)) {
                mime = result.value.metadata.value("mime_type", "application/json");
                contents.push_back({{"uri", uri}, {"mimeType", mime}, {"text", value->dump()}});
            }
            transport->send(response(request, Json{{"contents", std::move(contents)}})); return;
        }
        if (request.method == methods::kResourcesSubscribe || request.method == "resources/unsubscribe") {
            if (!config.expose_resources) {
                transport->send(error_response(request, -32601, "Resources are disabled"));
                return;
            }
            const auto uri = params.value("uri", std::string{});
            if (uri.empty()) {
                transport->send(error_response(request, -32602, "Missing resource URI"));
                return;
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (request.method == methods::kResourcesSubscribe) subscriptions.insert(uri);
                else subscriptions.erase(uri);
            }
            transport->send(response(request, Json::object()));
            return;
        }
        if (request.method == "prompts/list") {
            transport->send(response(request, Json{{"prompts", Json::array()}})); return;
        }
        transport->send(error_response(request, -32601, "Method not found"));
    }
};

McpServerBridge::McpServerBridge(ITransport::Ptr t, McpServerConfig c)
    : impl_(new Impl(std::move(t), std::move(c))) {}
McpServerBridge::~McpServerBridge() { stop(); }
void McpServerBridge::set_tool_handlers(ToolListFn list, ToolCallFn call) {
    std::lock_guard<std::mutex> lock(impl_->mutex); impl_->tool_list = std::move(list); impl_->tool_call = std::move(call);
}
void McpServerBridge::set_resource_handlers(ResourceListFn list, ResourceReadFn read) {
    std::lock_guard<std::mutex> lock(impl_->mutex); impl_->resource_list = std::move(list); impl_->resource_read = std::move(read);
}
Result<void> McpServerBridge::start() {
    if (!impl_->transport) return Result<void>::failure(NexusStatus::InvalidArgument);
    impl_->transport->set_receive_handler([this](IoEnvelope&& e) { impl_->receive(std::move(e)); });
    impl_->transport->set_state_handler([this](TransportState state, const std::string&) {
        if (state == TransportState::Closed || state == TransportState::Failed) {
            impl_->running.store(false);
            impl_->initialized.store(false);
        }
    });
    if (impl_->transport->state() == TransportState::Connected) {
        impl_->running.store(true);
        return Result<void>::success();
    }
    auto result = impl_->transport->open();
    if (result) impl_->running = true;
    return result;
}
void McpServerBridge::stop() {
    impl_->running.store(false);
    impl_->initialized.store(false);
    if (!impl_->transport) return;
    impl_->transport->set_receive_handler(nullptr);
    impl_->transport->set_state_handler(nullptr);
    impl_->transport->close();
}
bool McpServerBridge::is_running() const noexcept { return impl_->running.load(); }
Result<void> McpServerBridge::notify_resource_updated(const std::string& uri) {
    if (!is_running() || !impl_->transport)
        return Result<void>::failure(NexusStatus::NotConnected, "MCP server is not running");
    if (uri.empty()) return Result<void>::failure(NexusStatus::InvalidArgument, "resource URI is empty");
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->subscriptions.count(uri) == 0) return Result<void>::success();
    }
    IoEnvelope e; e.kind = MessageKind::Notification; e.method = methods::kResourcesUpdated; e.modality = Modality::Json; e.payload = Json{{"uri", uri}};
    return impl_->transport->send(std::move(e));
}
Result<void> McpServerBridge::notify_tools_changed() {
    if (!is_running() || !impl_->transport)
        return Result<void>::failure(NexusStatus::NotConnected, "MCP server is not running");
    IoEnvelope e; e.kind = MessageKind::Notification; e.method = methods::kToolsListChanged; e.modality = Modality::Json; e.payload = Json::object();
    return impl_->transport->send(std::move(e));
}
} // namespace simulacrum::nexus
