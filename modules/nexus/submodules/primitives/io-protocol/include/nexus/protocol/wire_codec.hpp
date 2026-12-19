#pragma once
#include "nexus/protocol/envelope.hpp"
#include "nexus/protocol/status.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>
namespace simulacrum::nexus {
enum class FramingMode:uint8_t{Ndjson=0,ContentLength,BinaryMux};
const char* framing_mode_name(FramingMode)noexcept; bool parse_framing_mode(std::string_view,FramingMode&)noexcept;
Result<Json> encode_jsonrpc(const IoEnvelope&); Result<IoEnvelope> decode_jsonrpc(const Json&); Result<std::vector<uint8_t>> encode_wire_frame(const IoEnvelope&,FramingMode);
class WireFrameDecoder{public:explicit WireFrameDecoder(FramingMode=FramingMode::Ndjson,size_t max_frame_bytes=4u*1024u*1024u);Result<std::vector<IoEnvelope>> feed(std::string_view);Result<std::vector<IoEnvelope>> feed(const uint8_t*,size_t);void reset();FramingMode mode()const noexcept{return mode_;}size_t max_frame_bytes()const noexcept{return max_frame_bytes_;}size_t buffered_bytes()const noexcept{return buffer_.size();}private:Result<std::vector<IoEnvelope>> decode_ndjson();Result<std::vector<IoEnvelope>> decode_content_length();Result<std::vector<IoEnvelope>> decode_binary_mux();FramingMode mode_;size_t max_frame_bytes_;std::vector<uint8_t> buffer_;};
}
