#include "fd_stream_transport.hpp"
#include <unistd.h>
namespace simulacrum::nexus {
namespace {
class StdioTransport final : public detail::FdStreamTransport {
public:
 explicit StdioTransport(const StdioTransportConfig& c):FdStreamTransport(STDIN_FILENO,STDOUT_FILENO,false,c.framing,c.max_frame_bytes,"stdio",false){}
};
}
ITransport::Ptr create_stdio_transport(const StdioTransportConfig& c){return std::make_shared<StdioTransport>(c);}
}
