#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::rag {

using MetadataMap = std::unordered_map<std::string, std::string>;

struct MetadataFilter {
    struct Condition {
        enum class Op { Equals, NotEquals, In };
        std::string key;
        Op op = Op::Equals;
        std::vector<std::string> values;
    };

    std::vector<Condition> conditions;

    MetadataFilter& equals(std::string key, std::string value) {
        conditions.push_back({std::move(key), Condition::Op::Equals, {std::move(value)}});
        return *this;
    }

    MetadataFilter& not_equals(std::string key, std::string value) {
        conditions.push_back({std::move(key), Condition::Op::NotEquals, {std::move(value)}});
        return *this;
    }

    MetadataFilter& in(std::string key, std::vector<std::string> values) {
        conditions.push_back({std::move(key), Condition::Op::In, std::move(values)});
        return *this;
    }

    bool empty() const { return conditions.empty(); }
};

} // namespace simulacrum::rag
