#pragma once

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::memoria {

// Optional cross-encoder/entailment hook; implementations may return an empty vector on failure.
class RerankerAdapter {
public:
    using Ptr = std::shared_ptr<RerankerAdapter>;
    virtual ~RerankerAdapter() = default;
    virtual bool ready() const = 0;
    virtual std::string model_id() const = 0;
    virtual std::vector<float> score_pairs(const std::string& query,
                                           const std::vector<std::string>& passages) = 0;
};

} // namespace simulacrum::memoria
