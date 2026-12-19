#pragma once

#include <string>
#include <cstdint>

namespace simulacrum::engine {

enum class EmbeddingPooling {
    Unspecified = -1,
    None        = 0,
    Mean        = 1,
    Cls         = 2,
    Last        = 3,
    Rank        = 4
};

inline const char* pooling_name(EmbeddingPooling p) {
    switch (p) {
        case EmbeddingPooling::None: return "none";
        case EmbeddingPooling::Mean: return "mean";
        case EmbeddingPooling::Cls:  return "cls";
        case EmbeddingPooling::Last: return "last";
        case EmbeddingPooling::Rank: return "rank";
        default:                     return "unspecified";
    }
}

struct EmbeddingIdentity {
    std::string      model_id;
    std::string      model_version;
    int32_t          dimension = 0;
    EmbeddingPooling pooling = EmbeddingPooling::Unspecified;
    bool             normalize = false;
    std::string      preprocessing_version;

    bool compatible_with(const EmbeddingIdentity& other) const {
        return model_id == other.model_id
            && model_version == other.model_version
            && dimension == other.dimension
            && pooling == other.pooling
            && normalize == other.normalize
            && preprocessing_version == other.preprocessing_version;
    }

    std::string to_string() const {
        return model_id + "@" + model_version + " (dim=" + std::to_string(dimension) +
               ", pool=" + pooling_name(pooling) +
               ", norm=" + (normalize ? "true" : "false") +
               ", preprocessing=" + preprocessing_version + ")";
    }
};

} // namespace simulacrum::engine
