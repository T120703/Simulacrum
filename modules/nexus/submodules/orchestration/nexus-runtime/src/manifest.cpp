#include "nexus/runtime/manifest.hpp"

#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <type_traits>

namespace simulacrum::nexus {
namespace {
using Json = nlohmann::json;

Result<Json> parse_json(const std::string& text) {
    try {
        return Result<Json>::success(Json::parse(text));
    } catch (const std::exception& error) {
        return Result<Json>::failure(NexusStatus::InvalidArgument, error.what());
    }
}

bool nonnegative_integer(const Json& object, const char* key, int64_t& out) {
    if (!object.contains(key)) return true;
    const auto& value = object.at(key);
    if (!value.is_number_integer() && !value.is_number_unsigned()) return false;
    if (value.is_number_unsigned()) {
        const auto n = value.get<uint64_t>();
        if (n > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
        out = static_cast<int64_t>(n);
    } else {
        out = value.get<int64_t>();
        if (out < 0) return false;
    }
    return true;
}

bool string_field(const Json& object, const char* key, std::string& out) {
    if (!object.contains(key)) return true;
    if (!object.at(key).is_string()) return false;
    out = object.at(key).get<std::string>();
    return true;
}

bool string_list(const Json& object, const char* key, std::vector<std::string>& out) {
    if (!object.contains(key)) return true;
    if (!object.at(key).is_array()) return false;
    for (const auto& value : object.at(key)) {
        if (!value.is_string()) return false;
        out.push_back(value.get<std::string>());
    }
    return true;
}

Result<Json> read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return Result<Json>::failure(NexusStatus::NotFound, "unable to open file: " + path);
    std::ostringstream contents;
    contents << input.rdbuf();
    if (input.bad()) return Result<Json>::failure(NexusStatus::NotFound, "unable to read file: " + path);
    return parse_json(contents.str());
}
} // namespace

const char* adapter_protocol_name(AdapterProtocol protocol) noexcept {
    switch (protocol) {
    case AdapterProtocol::NexusJsonRpc: return "nexus-jsonrpc";
    case AdapterProtocol::Mcp: return "mcp";
    }
    return "nexus-jsonrpc";
}

bool parse_adapter_protocol(std::string_view name, AdapterProtocol& out) noexcept {
    if (name == "nexus-jsonrpc" || name == "nexus") { out = AdapterProtocol::NexusJsonRpc; return true; }
    if (name == "mcp") { out = AdapterProtocol::Mcp; return true; }
    return false;
}

const char* manifest_transport_kind_name(ManifestTransportKind kind) noexcept {
    switch (kind) {
    case ManifestTransportKind::SubprocessStdio: return "subprocess_stdio";
    case ManifestTransportKind::UnixSocketClient: return "unix_socket_client";
    case ManifestTransportKind::Stdio: return "stdio";
    }
    return "subprocess_stdio";
}

bool parse_manifest_transport_kind(std::string_view name, ManifestTransportKind& out) noexcept {
    if (name == "subprocess_stdio" || name == "subprocess-stdio" || name == "subprocess") { out = ManifestTransportKind::SubprocessStdio; return true; }
    if (name == "unix_socket_client" || name == "unix-socket-client" ||
        name == "unix_socket" || name == "unix") {
        out = ManifestTransportKind::UnixSocketClient;
        return true;
    }
    if (name == "stdio") { out = ManifestTransportKind::Stdio; return true; }
    return false;
}

Result<NexusHubConfig> parse_nexus_config(const std::string& json_text) {
    auto parsed = parse_json(json_text);
    if (!parsed) return Result<NexusHubConfig>::failure(parsed.status, parsed.error_message);
    try {
        Json config = std::move(parsed.value);
        if (!config.is_object()) return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "config must be an object");
        if (config.contains("nexus")) config = config.at("nexus");
        if (!config.is_object()) return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "nexus config must be an object");
        NexusHubConfig result;
        if (!string_field(config, "manifest_dir", result.manifest_dir) ||
            !string_field(config, "unix_socket_listen_path", result.unix_socket_listen_path) ||
            !string_field(config, "auth_token", result.auth_token))
            return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid string config field");
        if (config.contains("listener_framing")) {
            if (!config.at("listener_framing").is_string() || !parse_framing_mode(config.at("listener_framing").get<std::string>(), result.listener_framing))
                return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid listener_framing");
        }
        int64_t n = result.manifest_scan_interval_ms;
        if (!nonnegative_integer(config, "manifest_scan_interval_ms", n)) return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid manifest_scan_interval_ms");
        result.manifest_scan_interval_ms = n;
        n = static_cast<int64_t>(result.max_queue_depth_per_endpoint);
        if (!nonnegative_integer(config, "max_queue_depth_per_endpoint", n) || n == 0) return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid max_queue_depth_per_endpoint");
        result.max_queue_depth_per_endpoint = static_cast<size_t>(n);
        n = static_cast<int64_t>(result.max_frame_bytes);
        if (!nonnegative_integer(config, "max_frame_bytes", n) || n == 0) return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid max_frame_bytes");
        result.max_frame_bytes = static_cast<size_t>(n);
        if (!nonnegative_integer(config, "handshake_timeout_ms", result.handshake_timeout_ms) || result.handshake_timeout_ms == 0 ||
            !nonnegative_integer(config, "default_request_timeout_ms", result.default_request_timeout_ms) || result.default_request_timeout_ms == 0)
            return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid timeout");
        if (config.contains("start_clock_driver")) {
            if (!config.at("start_clock_driver").is_boolean()) return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, "invalid start_clock_driver");
            result.start_clock_driver = config.at("start_clock_driver").get<bool>();
        }
        return Result<NexusHubConfig>::success(std::move(result));
    } catch (const std::exception& error) {
        return Result<NexusHubConfig>::failure(NexusStatus::InvalidArgument, error.what());
    }
}

Result<NexusHubConfig> load_nexus_config(const std::string& json_path) {
    auto parsed = read_file(json_path);
    if (!parsed) return Result<NexusHubConfig>::failure(parsed.status, parsed.error_message);
    return parse_nexus_config(parsed.value.dump());
}

Result<EndpointManifest> parse_endpoint_manifest(const std::string& json_text) {
    auto parsed = parse_json(json_text);
    if (!parsed) return Result<EndpointManifest>::failure(parsed.status, parsed.error_message);
    try {
        const Json& json = parsed.value;
        if (!json.is_object()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "manifest must be an object");
        EndpointManifest result;
        if (!string_field(json, "id", result.id) || result.id.empty()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "missing or invalid id");
        if (json.contains("enabled")) { if (!json.at("enabled").is_boolean()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid enabled"); result.enabled = json.at("enabled").get<bool>(); }
        if (json.contains("protocol") && (!json.at("protocol").is_string() || !parse_adapter_protocol(json.at("protocol").get<std::string>(), result.protocol)))
            return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid protocol");
        const Json* transport = &json;
        if (json.contains("transport")) {
            if (!json.at("transport").is_object())
                return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "transport must be an object");
            transport = &json.at("transport");
        }
        std::string type;
        if (!string_field(*transport, "type", type) ||
            (!type.empty() && !parse_manifest_transport_kind(type, result.transport)) ||
            (result.enabled && type.empty()))
            return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "missing or invalid transport type");
        if (!string_field(*transport, "command", result.command) ||
            !string_field(*transport, "working_dir", result.working_dir) ||
            !string_field(*transport, "socket_path", result.socket_path) ||
            !string_list(*transport, "args", result.args))
            return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid transport fields");
        if (result.enabled && result.transport == ManifestTransportKind::SubprocessStdio && result.command.empty()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "missing transport command");
        if (result.enabled && result.transport == ManifestTransportKind::UnixSocketClient && result.socket_path.empty()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "missing socket_path");
        if (transport->contains("framing") && (!transport->at("framing").is_string() || !parse_framing_mode(transport->at("framing").get<std::string>(), result.framing)))
            return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid framing");
        if (transport->contains("env")) {
            if (!transport->at("env").is_object()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "env must be object");
            for (auto it = transport->at("env").begin(); it != transport->at("env").end(); ++it) {
                if (!it.value().is_string()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "env values must be strings");
                result.env.emplace(it.key(), it.value().get<std::string>());
            }
        }
        const Json* policy = &json;
        if (json.contains("policy")) { if (!json.at("policy").is_object()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "policy must be object"); policy = &json.at("policy"); }
        if (policy->contains("auto_restart")) { if (!policy->at("auto_restart").is_boolean()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid auto_restart"); result.auto_restart = policy->at("auto_restart").get<bool>(); }
        int64_t backoff = result.restart_backoff_ms;
        if (!nonnegative_integer(*policy, "restart_backoff_ms", backoff)) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid restart_backoff_ms");
        result.restart_backoff_ms = backoff;
        int64_t restarts = result.max_restarts;
        if (!nonnegative_integer(*policy, "max_restarts", restarts) || restarts > std::numeric_limits<int>::max()) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid max_restarts");
        result.max_restarts = static_cast<int>(restarts);
        if (policy->contains("max_risk_tier") && (!policy->at("max_risk_tier").is_string() || !parse_risk_tier(policy->at("max_risk_tier").get<std::string>(), result.max_risk_tier))) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid max_risk_tier");
        if (!string_list(*policy, "allowed_methods", result.allowed_methods) || !string_list(*policy, "root_uris", result.root_uris)) return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, "invalid policy lists");
        return Result<EndpointManifest>::success(std::move(result));
    } catch (const std::exception& error) {
        return Result<EndpointManifest>::failure(NexusStatus::InvalidArgument, error.what());
    }
}

Result<EndpointManifest> load_endpoint_manifest(const std::string& json_path) {
    auto parsed = read_file(json_path);
    if (!parsed) return Result<EndpointManifest>::failure(parsed.status, parsed.error_message);
    return parse_endpoint_manifest(parsed.value.dump());
}

} // namespace simulacrum::nexus
