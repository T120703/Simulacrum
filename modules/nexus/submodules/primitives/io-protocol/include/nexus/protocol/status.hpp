#pragma once
#include <cstdint>
#include <string>
#include <utility>
namespace simulacrum::nexus {
enum class NexusStatus : uint8_t { Ok=0, InvalidArgument, InvalidMessage, NotFound, AlreadyExists, NotConnected, Closed, Timeout, Busy, BackpressureDropped, PermissionDenied, UnsupportedCapability, ProtocolError, TransportError, ProcessError, InternalError };
const char* nexus_status_name(NexusStatus status) noexcept;
template<typename T> struct Result { NexusStatus status=NexusStatus::Ok; std::string error_message; T value{}; bool ok()const noexcept{return status==NexusStatus::Ok;} explicit operator bool()const noexcept{return ok();} static Result<T> success(T v){return {NexusStatus::Ok,{},std::move(v)};} static Result<T> failure(NexusStatus s,std::string m={}){return {s,std::move(m),T{}};} };
template<> struct Result<void> { NexusStatus status=NexusStatus::Ok; std::string error_message; bool ok()const noexcept{return status==NexusStatus::Ok;} explicit operator bool()const noexcept{return ok();} static Result<void> success(){return {NexusStatus::Ok,{}};} static Result<void> failure(NexusStatus s,std::string m={}){return {s,std::move(m)};} };
}
