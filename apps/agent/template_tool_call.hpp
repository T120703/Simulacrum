#pragma once
#include "machina/request.hpp"
#include "memoria/memoria.hpp"
#include <algorithm>
#include <set>
#include <stdexcept>
#include <string_view>

namespace simulacrum::agent {

// LFM3 render_tool_calls emits unquoted strings and JSON for structured arguments.
// Convert exactly one complete call before applying the normal role-specific checks.
inline std::string normalize_tool_call(const std::string& raw, const machina::GenerateRequest& req) {
    using memoria::Json;
    using View = std::string_view;
    View input(raw);
    auto skip_space = [&] {
        const auto pos = input.find_first_not_of(" \t\r\n");
        input.remove_prefix(pos == View::npos ? input.size() : pos);
    };
    auto consume = [&](View token) {
        skip_space();
        if (input.substr(0, token.size()) != token) return false;
        input.remove_prefix(token.size());
        return true;
    };
    if (!consume("<tool_call>") || !consume("<function=")) return raw;
    auto require = [](bool ok) {
        if (!ok) throw std::runtime_error("Format atau parameter tool_call template tidak valid.");
    };
    require(raw.size() <= 16384 && raw.find('\0') == std::string::npos);
    auto name = [&] {
        const auto end = input.find('>');
        require(end != View::npos && end > 0);
        std::string key(input.substr(0,end));
        input.remove_prefix(end+1);
        return key;
    };
    const auto function = name();
    const auto& tools = std::get<machina::ChatInput>(req.input).tools;
    const auto tool = std::find_if(tools.begin(), tools.end(),
                                   [&](const auto& t) { return t.name == function; });
    require(tool != tools.end());
    const auto schema = Json::parse(tool->parameters);
    const auto& props = schema.at("properties");
    Json args = Json::object();
    while (consume("<parameter=")) {
        const auto key = name();
        require(props.contains(key) && !args.contains(key));
        constexpr View close = "</parameter>";
        const auto end = input.find(close);
        require(end != View::npos);
        auto value = input.substr(0,end);
        input.remove_prefix(end+close.size());
        for (View tag : {"<parameter=", "<function=", "</function>", "<tool_call>", "</tool_call>"})
            require(value.find(tag) == View::npos);
        // Remove only the template's framing newlines, preserving multiline payloads.
        if (value.substr(0,2) == "\r\n") value.remove_prefix(2);
        else if (!value.empty() && value.front() == '\n') value.remove_prefix(1);
        if (!value.empty() && value.back() == '\n') {
            value.remove_suffix(1);
            if (!value.empty() && value.back() == '\r') value.remove_suffix(1);
        }
        const auto& prop = props.at(key);
        const auto type = prop.at("type").get<std::string>();
        if (type == "string") args[key] = std::string(value);
        else {
            std::vector<std::set<std::string>> keys;
            auto arg = Json::parse(value.begin(), value.end(), [&](int depth, Json::parse_event_t event, Json& v) {
                require(depth <= 8);
                if (event == Json::parse_event_t::object_start) keys.emplace_back();
                if (event == Json::parse_event_t::key) require(keys.back().insert(v.get<std::string>()).second);
                if (event == Json::parse_event_t::object_end) keys.pop_back();
                return true;
            }, false);
            require((type=="array" && arg.is_array()) || (type=="object" && arg.is_object()) ||
                    (type=="integer" && arg.is_number_integer()) || (type=="number" && arg.is_number()) ||
                    (type=="boolean" && arg.is_boolean()));
            args[key] = std::move(arg);
        }
        if (prop.contains("enum")) {
            const auto& values = prop.at("enum");
            require(std::find(values.begin(), values.end(), args.at(key)) != values.end());
        }
    }
    require(consume("</function>") && consume("</tool_call>"));
    skip_space();
    require(input.empty());
    for (const auto& key : schema.value("required", std::vector<std::string>{})) require(args.contains(key));
    return "<tool_call>" + Json{{"name",function},{"arguments",args}}.dump() + "</tool_call>";
}
} // namespace simulacrum::agent
