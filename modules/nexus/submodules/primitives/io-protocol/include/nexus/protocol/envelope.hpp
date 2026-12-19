#pragma once
#include "nexus/clock/clock_types.hpp"
#include <nlohmann/json.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
namespace simulacrum::nexus {
using Json=nlohmann::json;
enum class MessageKind:uint8_t{Request=0,Response,Notification,StreamChunk,StreamEnd,Control,ClockUpdate};
enum class Modality:uint8_t{None=0,Text,Json,AudioPcm,Binary,Tool,Resource,Prompt,Approval,Telemetry};
const char* message_kind_name(MessageKind)noexcept; bool parse_message_kind(std::string_view,MessageKind&)noexcept;
const char* modality_name(Modality)noexcept; bool parse_modality(std::string_view,Modality&)noexcept;
struct AudioChunk{std::vector<float> samples;int32_t sample_rate=16000;uint16_t channels=1;bool is_final=false;};
struct BinaryBlob{std::string mime_type;std::vector<uint8_t> bytes;};
using IoPayload=std::variant<std::monostate,std::string,Json,AudioChunk,BinaryBlob>;
struct IoError{int32_t code=0;std::string message;Json data=Json::object();};
namespace methods {
inline constexpr const char* kNexusHello="nexus/hello"; inline constexpr const char* kNexusBye="nexus/bye"; inline constexpr const char* kNexusPing="nexus/ping";
inline constexpr const char* kChatInput="chat/input"; inline constexpr const char* kChatCommand="chat/command"; inline constexpr const char* kChatToken="chat/token"; inline constexpr const char* kChatReasoning="chat/reasoning"; inline constexpr const char* kChatDone="chat/done";
inline constexpr const char* kAudioInput="audio/input"; inline constexpr const char* kAudioOutput="audio/output"; inline constexpr const char* kOutboxEmit="outbox/emit"; inline constexpr const char* kApprovalRequest="approval/request"; inline constexpr const char* kApprovalResponse="approval/response"; inline constexpr const char* kCognitiveContext="cognitive/context";
inline constexpr const char* kToolsList="tools/list"; inline constexpr const char* kToolsCall="tools/call"; inline constexpr const char* kResourcesList="resources/list"; inline constexpr const char* kResourcesRead="resources/read"; inline constexpr const char* kResourcesSubscribe="resources/subscribe"; inline constexpr const char* kResourcesUpdated="notifications/resources/updated"; inline constexpr const char* kToolsListChanged="notifications/tools/list_changed"; inline constexpr const char* kControlCancel="control/cancel"; inline constexpr const char* kClockUpdate="clock/update";
}
struct IoEnvelope{std::string id,correlation_id,session_id,source_endpoint,target_endpoint;MessageKind kind=MessageKind::Notification;Modality modality=Modality::None;std::string method;Json metadata=Json::object();IoPayload payload;std::optional<IoError> error;ClockStamp stamp{};bool is_error()const noexcept{return error.has_value();}};
IoEnvelope make_clock_envelope(const ClockEvent&,std::string source_endpoint="nexus.clock",std::string target_endpoint="");
}
