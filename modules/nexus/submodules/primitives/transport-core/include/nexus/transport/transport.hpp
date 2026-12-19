#pragma once
#include "nexus/protocol/envelope.hpp"
#include "nexus/protocol/status.hpp"
#include "nexus/protocol/wire_codec.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
namespace simulacrum::nexus {
enum class TransportState : uint8_t { Disconnected, Connecting, Connected, Closing, Closed, Failed };
const char* transport_state_name(TransportState) noexcept;
using EnvelopeHandler = std::function<void(IoEnvelope&&)>;
using StateHandler = std::function<void(TransportState, const std::string&)>;
class ITransport {
public:
    using Ptr = std::shared_ptr<ITransport>;
    virtual ~ITransport() = default;
    virtual Result<void> open() = 0;
    virtual void close() = 0;
    virtual TransportState state() const noexcept = 0;
    virtual Result<void> send(IoEnvelope) = 0;
    virtual void set_receive_handler(EnvelopeHandler) = 0;
    virtual void set_state_handler(StateHandler) = 0;
    virtual std::string transport_name() const = 0;
};
class ITransportListener {
public:
    using AcceptHandler = std::function<void(ITransport::Ptr)>;
    virtual ~ITransportListener() = default;
    virtual Result<void> start(AcceptHandler) = 0;
    virtual void stop() = 0;
    virtual bool is_listening() const noexcept = 0;
    virtual std::string bind_address() const = 0;
};
struct InProcessConfig { size_t max_queue_depth=256; bool async_dispatch=true; };
struct InProcessPair { ITransport::Ptr host_side, endpoint_side; };
InProcessPair create_in_process_transport_pair(const InProcessConfig& config = {});
struct StdioTransportConfig { FramingMode framing=FramingMode::Ndjson; size_t max_frame_bytes=4u*1024u*1024u; };
ITransport::Ptr create_stdio_transport(const StdioTransportConfig& config = {});
struct SubprocessTransportConfig {
    std::string command; std::vector<std::string> args; std::string working_dir;
    std::unordered_map<std::string,std::string> env;
    FramingMode framing=FramingMode::Ndjson; size_t max_frame_bytes=4u*1024u*1024u;
    int64_t graceful_stop_ms=2000; std::function<void(const std::string&)> on_stderr_line;
};
ITransport::Ptr create_subprocess_stdio_transport(const SubprocessTransportConfig& config);
struct UnixSocketConfig { std::string socket_path; FramingMode framing=FramingMode::Ndjson; size_t max_frame_bytes=4u*1024u*1024u; bool unlink_on_bind=true; };
ITransport::Ptr create_unix_socket_client(const UnixSocketConfig& config);
std::shared_ptr<ITransportListener> create_unix_socket_listener(const UnixSocketConfig& config);
}
