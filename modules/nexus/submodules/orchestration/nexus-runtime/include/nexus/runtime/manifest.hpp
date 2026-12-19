#pragma once

#include "nexus/protocol/capabilities.hpp"
#include "nexus/protocol/status.hpp"
#include "nexus/protocol/wire_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace simulacrum::nexus {

enum class AdapterProtocol : uint8_t {
    NexusJsonRpc = 0,
    Mcp
};

enum class ManifestTransportKind : uint8_t {
    SubprocessStdio = 0,
    UnixSocketClient,
    Stdio
};

const char* adapter_protocol_name(AdapterProtocol protocol) noexcept;
bool parse_adapter_protocol(std::string_view name, AdapterProtocol& out) noexcept;

const char* manifest_transport_kind_name(ManifestTransportKind kind) noexcept;
bool parse_manifest_transport_kind(std::string_view name, ManifestTransportKind& out) noexcept;

struct EndpointManifest {
    std::string id;
    bool enabled = true;
    AdapterProtocol protocol = AdapterProtocol::NexusJsonRpc;
    ManifestTransportKind transport = ManifestTransportKind::SubprocessStdio;
    FramingMode framing = FramingMode::Ndjson;
    std::string command;
    std::vector<std::string> args;
    std::string working_dir;
    std::unordered_map<std::string, std::string> env;
    std::string socket_path;
    bool auto_restart = true;
    int64_t restart_backoff_ms = 1000;
    int max_restarts = 5;
    RiskTier max_risk_tier = RiskTier::ReadOnly;
    std::vector<std::string> allowed_methods;
    std::vector<std::string> root_uris;
};

struct NexusHubConfig {
    std::string manifest_dir = "config/nexus.d";
    int64_t manifest_scan_interval_ms = 2000;
    std::string unix_socket_listen_path;
    FramingMode listener_framing = FramingMode::Ndjson;
    std::string auth_token;
    size_t max_queue_depth_per_endpoint = 256;
    size_t max_frame_bytes = 4u * 1024u * 1024u;
    int64_t handshake_timeout_ms = 5000;
    int64_t default_request_timeout_ms = 30000;
    bool start_clock_driver = true;
};

Result<NexusHubConfig> parse_nexus_config(const std::string& json_text);
Result<NexusHubConfig> load_nexus_config(const std::string& json_path);
Result<EndpointManifest> parse_endpoint_manifest(const std::string& json_text);
Result<EndpointManifest> load_endpoint_manifest(const std::string& json_path);

} // namespace simulacrum::nexus
