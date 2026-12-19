#pragma once

#include "rag-store/store_config.hpp"
#include "rag-store/store_types.hpp"

namespace simulacrum::rag {

inline bool metadata_matches(const MetadataMap& meta, const MetadataFilter& filter) noexcept {
    for (const auto& cond : filter.conditions) {
        auto it = meta.find(cond.key);
        if (cond.op == MetadataFilter::Condition::Op::Equals) {
            if (cond.values.empty() || it == meta.end() || it->second != cond.values[0]) {
                return false;
            }
        } else if (cond.op == MetadataFilter::Condition::Op::NotEquals) {
            if (!cond.values.empty() && it != meta.end() && it->second == cond.values[0]) {
                return false;
            }
        } else if (cond.op == MetadataFilter::Condition::Op::In) {
            if (it == meta.end()) return false;
            bool found = false;
            for (const auto& v : cond.values) {
                if (it->second == v) {
                    found = true;
                    break;
                }
            }
            if (!found) return false;
        }
    }
    return true;
}

} // namespace simulacrum::rag
