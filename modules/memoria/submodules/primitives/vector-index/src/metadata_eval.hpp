#pragma once
#include "memoria/vector_index/vector_types.hpp"
namespace simulacrum::memoria {
inline bool metadata_matches(const MetadataMap& metadata, const MetadataFilter& filter) noexcept {
    for (const auto& condition : filter.conditions) {
        const auto it = metadata.find(condition.key);
        switch (condition.op) {
            case MetadataFilter::Condition::Op::Equals:
                if (condition.values.empty() || it == metadata.end() || it->second != condition.values.front()) return false;
                break;
            case MetadataFilter::Condition::Op::NotEquals:
                if (!condition.values.empty() && it != metadata.end() && it->second == condition.values.front()) return false;
                break;
            case MetadataFilter::Condition::Op::In:
                if (it == metadata.end()) return false;
                { bool found = false; for (const auto& value : condition.values) if (it->second == value) { found = true; break; }
                  if (!found) return false; }
                break;
        }
    }
    return true;
}
} // namespace simulacrum::memoria
