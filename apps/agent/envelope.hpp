#pragma once
#include "memoria/memoria.hpp"
#include <set>
namespace simulacrum::agent {
// Decode only complete generations. Reject duplicate keys before JSON normalizes them.
inline std::pair<bool,memoria::Json> envelope(const std::string& raw) {
    using memoria::Json;
    auto fail=[&]() -> void {
        std::string preview;
        for (char c : raw) {
            if (preview.size() >= 100) { preview += "..."; break; }
            preview.push_back((c == '\n' || c == '\r' || c == '\t') ? ' ' : c);
        }
        throw std::runtime_error(preview.empty()
            ? "Format keluaran model tidak valid (kosong)."
            : "Format keluaran model tidak valid: " + preview);
    };
    auto require=[&](bool valid) { if (!valid) fail(); };
    const auto start = raw.find_first_not_of(" \r\n\t");
    require(start!=std::string::npos && raw.size()<=4096);
    auto body = raw.substr(start,raw.find_last_not_of(" \r\n\t")-start+1);
    // Allow a single outer markdown code fence (e.g. ```json\n{...}\n```) without surrounding prose.
    if (body.size() >= 6 && body.rfind("```", 0) == 0 && body.rfind("```") == body.size() - 3) {
        const auto nl = body.find('\n');
        if (nl != std::string::npos && nl + 1 < body.size() - 3) {
            auto inner = body.substr(nl + 1, body.size() - 3 - (nl + 1));
            if (inner.find("```") == std::string::npos) {
                const auto a = inner.find_first_not_of(" \r\n\t");
                require(a != std::string::npos);
                body = inner.substr(a, inner.find_last_not_of(" \r\n\t") - a + 1);
            }
        }
    }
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
