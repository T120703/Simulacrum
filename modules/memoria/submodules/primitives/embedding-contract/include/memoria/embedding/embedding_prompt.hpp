#pragma once

#include "memoria/common/core_types.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace simulacrum::memoria {

enum class PromptPreset : uint8_t { None = 0, EmbeddingGemma2 = 1, Custom = 2 };

inline const char* prompt_preset_name(PromptPreset preset) noexcept {
    switch (preset) {
        case PromptPreset::None: return "none";
        case PromptPreset::EmbeddingGemma2: return "embeddinggemma2";
        case PromptPreset::Custom: return "custom";
    }
    return "none";
}

inline bool parse_prompt_preset(const std::string& text, PromptPreset& preset) noexcept {
    if (text.empty() || text == "none") preset = PromptPreset::None;
    else if (text == "embeddinggemma2") preset = PromptPreset::EmbeddingGemma2;
    else if (text == "custom") preset = PromptPreset::Custom;
    else return false;
    return true;
}

struct EmbeddingPromptProfile {
    PromptPreset preset = PromptPreset::None;
    std::string document_template;
    std::string empty_title_fallback = "none";
    EmbeddingTask default_query_task = EmbeddingTask::SearchResult;
    std::map<EmbeddingTask, std::string> query_templates;
    int32_t mrl_dimension = 0;

    static EmbeddingPromptProfile none(int32_t mrl_dim = 0);
    static EmbeddingPromptProfile embedding_gemma2(int32_t mrl_dim = 0);
    static EmbeddingPromptProfile from_json(const Json& json);
    Json to_json() const;

    std::string format_document(const std::string& text, const std::string& title = "") const;
    std::string format_query(const std::string& query,
                             EmbeddingTask task = EmbeddingTask::SearchResult,
                             const std::string& custom_instruction = "") const;
    std::vector<float> apply_mrl(const std::vector<float>& raw) const;
};

} // namespace simulacrum::memoria
