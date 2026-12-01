#pragma once

#include "runtime-engine/embedding_identity.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <cstddef>
#include <string>
#include <vector>
#include <cstdint>

namespace simulacrum::engine {

struct EmbeddingResult {
    std::vector<float> values;
    int32_t            dimension = 0;
    EmbeddingIdentity  identity;
    bool valid() const { return !values.empty(); }
};

struct BatchEmbeddingResult {
    struct Item {
        size_t input_index = 0;
        OperationStatus status = OperationStatus::Success;
        EmbeddingResult embedding;
        std::string error_message;

        bool ok() const { return status == OperationStatus::Success; }
    };

    std::vector<Item> items;

    size_t successful_count() const {
        size_t count = 0;
        for (const auto& item : items) if (item.ok()) ++count;
        return count;
    }
    size_t failed_count() const { return items.size() - successful_count(); }
    bool valid() const { return !items.empty(); }
};

} // namespace simulacrum::engine
