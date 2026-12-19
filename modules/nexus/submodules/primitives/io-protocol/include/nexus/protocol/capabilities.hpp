#pragma once
#include "nexus/clock/clock_types.hpp"
#include "nexus/protocol/envelope.hpp"
#include "nexus/protocol/status.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
namespace simulacrum::nexus {
enum class EndpointRole:uint8_t{UserIo=0,ToolProvider,Sensor,Actuator,Monitor,McpServer,Bridge}; enum class RiskTier:uint8_t{ReadOnly=0,WorkspaceWrite,SideEffectExec,Privileged};
const char* endpoint_role_name(EndpointRole)noexcept; bool parse_endpoint_role(std::string_view,EndpointRole&)noexcept; const char* risk_tier_name(RiskTier)noexcept; bool parse_risk_tier(std::string_view,RiskTier&)noexcept; bool parse_clock_event_kind(std::string_view,ClockEventKind&)noexcept;
struct ToolDescriptor{std::string name,description;Json input_schema=Json::object();RiskTier risk_tier=RiskTier::ReadOnly;};
struct ResourceDescriptor{std::string uri,name,description,mime_type;bool subscribable=false;};
struct PromptDescriptor{std::string name,description;Json arguments_schema=Json::object();};
struct ClockSubscription{int64_t tick_interval_ms=0;std::vector<ClockEventKind> events;int64_t idle_threshold_ms=0;};
struct EndpointCapabilities{std::string endpoint_id,display_name,protocol_version="1.0",auth_token;std::vector<EndpointRole> roles;std::vector<Modality> input_modalities,output_modalities;bool supports_streaming=false,supports_proactive_push=false,supports_approval=false,supports_binary_frames=false;std::vector<std::string> event_subscriptions;ClockSubscription clock;std::vector<ToolDescriptor> tools;std::vector<ResourceDescriptor> resources;std::vector<PromptDescriptor> prompts;Json extensions=Json::object();bool supports_role(EndpointRole)const noexcept;bool matches_subscription(const std::string&)const noexcept;};
bool match_method_pattern(std::string_view,std::string_view)noexcept; Json capabilities_to_json(const EndpointCapabilities&); Result<EndpointCapabilities> capabilities_from_json(const Json&);
}
