#pragma once
#include "memoria/memoria.hpp"
#include <set>
namespace simulacrum::agent {
// Decode only complete generations. Reject duplicate keys before JSON normalizes them.
inline std::pair<bool,memoria::Json> envelope(const std::string& raw) {
    using memoria::Json;
    auto require=[](bool valid) {
        if (!valid) throw std::runtime_error("Format keluaran model tidak valid.");
    };
    const auto start = raw.find_first_not_of(" \r\n\t");
    require(start!=std::string::npos && raw.size()<=4096);
    auto body = raw.substr(start,raw.find_last_not_of(" \r\n\t")-start+1);
    const std::string open="<tool_call>", close="</tool_call>";
    const bool tool = body.find(open)==0;
    if (tool) {
        require(body.size()>open.size()+close.size() && body.find(close)==body.size()-close.size());
        body = body.substr(open.size(),body.size()-open.size()-close.size());
    }
    std::set<std::string> keys;
    auto obj = Json::parse(body,[&](int depth, Json::parse_event_t event, Json& value){
        require(depth<=3);
        if (event==Json::parse_event_t::key) require(keys.insert(value.get<std::string>()).second);
        return true;
    },false);
    require(obj.is_object() && obj.size()==2);
    return {tool,std::move(obj)};
}
}
