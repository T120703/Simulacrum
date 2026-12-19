#pragma once

#include "memoria/embedding/embedding_prompt.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::memoria {

struct EmbeddingIdentityInfo {
    std::string model_id;
    std::string model_version;
    int32_t dimension = 0;
    std::string pooling = "unspecified";
    bool normalize = true;
    std::string preprocessing_version;
    std::string document_prompt_template;
    std::string empty_title_fallback = "none";
    int32_t mrl_dimension = 0;

    std::string canonical_string() const;
};

struct DocumentEmbedInput {
    std::string text;
    std::string title;
};

class EmbeddingAdapter {
public:
    using Ptr = std::shared_ptr<EmbeddingAdapter>;
    virtual ~EmbeddingAdapter() = default;
    virtual bool initialize(const std::string& config_path) = 0;
    virtual bool ready() const = 0;
    virtual int32_t dimension() const = 0;
    virtual EmbeddingIdentityInfo identity() const = 0;
    virtual std::vector<float> embed(const std::string& raw_text) = 0;

    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts);
    void set_prompt_profile(EmbeddingPromptProfile profile);
    const EmbeddingPromptProfile& prompt_profile() const noexcept;
    int32_t effective_dimension() const;
    EmbeddingIdentityInfo effective_identity() const;
    virtual std::vector<float> embed_document(const std::string& text, const std::string& title = "");
    virtual std::vector<std::vector<float>> embed_document_batch(const std::vector<DocumentEmbedInput>& items);
    virtual std::vector<float> embed_query(const std::string& query,
                                           EmbeddingTask task = EmbeddingTask::SearchResult,
                                           const std::string& custom_instruction = "");
protected:
    EmbeddingPromptProfile prompt_profile_;
};

} // namespace simulacrum::memoria
