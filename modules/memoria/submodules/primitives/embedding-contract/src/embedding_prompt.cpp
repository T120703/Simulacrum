#include "memoria/embedding/embedding_prompt.hpp"
#include "memoria/embedding/embedding_adapter.hpp"

#include "memoria/common/math_utils.hpp"

#include <stdexcept>
#include <utility>

namespace simulacrum::memoria {
namespace {
std::string replace_all(std::string text, const std::string& needle, const std::string& replacement) {
    if (needle.empty()) return text;
    size_t position = 0;
    while ((position = text.find(needle, position)) != std::string::npos) {
        text.replace(position, needle.size(), replacement);
        position += replacement.size();
    }
    return text;
}
}

EmbeddingPromptProfile EmbeddingPromptProfile::none(int32_t mrl_dim) {
    if (mrl_dim < 0) throw std::invalid_argument("mrl_dimension must be non-negative");
    EmbeddingPromptProfile profile;
    profile.preset = PromptPreset::None;
    profile.mrl_dimension = mrl_dim;
    return profile;
}

EmbeddingPromptProfile EmbeddingPromptProfile::embedding_gemma2(int32_t mrl_dim) {
    if (mrl_dim < 0) throw std::invalid_argument("mrl_dimension must be non-negative");
    EmbeddingPromptProfile profile;
    profile.preset = PromptPreset::EmbeddingGemma2;
    profile.document_template = "title: {title} | text: {text}";
    profile.empty_title_fallback = "none";
    profile.default_query_task = EmbeddingTask::SearchResult;
    profile.mrl_dimension = mrl_dim;
    profile.query_templates = {
        {EmbeddingTask::SearchResult, "task: search result | query: {query}"},
        {EmbeddingTask::QuestionAnswering, "task: question answering | query: {query}"},
        {EmbeddingTask::FactChecking, "task: fact checking | query: {query}"},
        {EmbeddingTask::CodeRetrieval, "task: code retrieval | query: {query}"},
        {EmbeddingTask::SentenceSimilarity, "task: sentence similarity | query: {query}"},
        {EmbeddingTask::Clustering, "task: clustering | query: {query}"},
        {EmbeddingTask::Classification, "task: classification | query: {query}"},
        {EmbeddingTask::Custom, "task: {instruction} | query: {query}"}
    };
    return profile;
}

EmbeddingPromptProfile EmbeddingPromptProfile::from_json(const Json& json) {
    if (!json.is_object()) throw std::invalid_argument("embedding prompt profile must be an object");
    PromptPreset preset = PromptPreset::None;
    if (json.contains("preset") &&
        (!json["preset"].is_string() || !parse_prompt_preset(json["preset"].get<std::string>(), preset))) {
        throw std::invalid_argument("invalid embedding prompt preset");
    }
    const int32_t mrl = json.value("mrl_dimension", 0);
    if (mrl < 0) throw std::invalid_argument("mrl_dimension must be non-negative");
    EmbeddingPromptProfile profile = preset == PromptPreset::EmbeddingGemma2
        ? embedding_gemma2(mrl) : none(mrl);
    profile.preset = preset;
    if (json.contains("document_template")) {
        if (!json["document_template"].is_string()) throw std::invalid_argument("document_template must be a string");
        profile.document_template = json["document_template"].get<std::string>();
    }
    if (json.contains("empty_title_fallback")) {
        if (!json["empty_title_fallback"].is_string()) throw std::invalid_argument("empty_title_fallback must be a string");
        profile.empty_title_fallback = json["empty_title_fallback"].get<std::string>();
    }
    if (json.contains("default_query_task")) {
        EmbeddingTask task = EmbeddingTask::SearchResult;
        if (!json["default_query_task"].is_string() ||
            !parse_embedding_task(json["default_query_task"].get<std::string>(), task)) {
            throw std::invalid_argument("invalid default_query_task");
        }
        profile.default_query_task = task;
    }
    if (json.contains("query_templates")) {
        const auto& templates = json["query_templates"];
        if (!templates.is_object()) throw std::invalid_argument("query_templates must be an object");
        profile.query_templates.clear();
        for (auto it = templates.begin(); it != templates.end(); ++it) {
            EmbeddingTask task = EmbeddingTask::SearchResult;
            if (!parse_embedding_task(it.key(), task) || !it.value().is_string()) {
                throw std::invalid_argument("invalid query template: " + it.key());
            }
            profile.query_templates.emplace(task, it.value().get<std::string>());
        }
    }
    return profile;
}

Json EmbeddingPromptProfile::to_json() const {
    Json templates = Json::object();
    for (const auto& item : query_templates) templates[embedding_task_name(item.first)] = item.second;
    return Json{{"preset", prompt_preset_name(preset)},
                {"document_template", document_template},
                {"empty_title_fallback", empty_title_fallback},
                {"default_query_task", embedding_task_name(default_query_task)},
                {"query_templates", std::move(templates)},
                {"mrl_dimension", mrl_dimension}};
}

std::string EmbeddingPromptProfile::format_document(const std::string& text, const std::string& title) const {
    if (document_template.empty()) return text;
    std::string formatted = replace_all(document_template, "{title}", title.empty() ? empty_title_fallback : title);
    return replace_all(std::move(formatted), "{text}", text);
}

std::string EmbeddingPromptProfile::format_query(const std::string& query, EmbeddingTask task,
                                                const std::string& custom_instruction) const {
    auto it = query_templates.find(task);
    if (it == query_templates.end()) it = query_templates.find(default_query_task);
    if (it == query_templates.end()) return query;
    const std::string instruction = custom_instruction.empty() ? "search result" : custom_instruction;
    std::string formatted = replace_all(it->second, "{instruction}", instruction);
    return replace_all(std::move(formatted), "{query}", query);
}

std::vector<float> EmbeddingPromptProfile::apply_mrl(const std::vector<float>& raw) const {
    return mrl_truncate_and_normalize(raw, mrl_dimension);
}

std::string EmbeddingIdentityInfo::canonical_string() const {
    std::string result = model_id + "|" + model_version + "|" + std::to_string(dimension) +
        "|" + pooling + "|" + (normalize ? "1" : "0") + "|" + preprocessing_version;
    if (!document_prompt_template.empty() || mrl_dimension > 0) {
        result += "|doc=" + document_prompt_template + "|empty_title=" + empty_title_fallback +
                  "|mrl=" + std::to_string(mrl_dimension);
    }
    return result;
}

std::vector<std::vector<float>> EmbeddingAdapter::embed_batch(const std::vector<std::string>& texts) {
    std::vector<std::vector<float>> vectors;
    vectors.reserve(texts.size());
    for (const auto& text : texts) vectors.push_back(embed(text));
    return vectors;
}

void EmbeddingAdapter::set_prompt_profile(EmbeddingPromptProfile profile) {
    prompt_profile_ = std::move(profile);
}

const EmbeddingPromptProfile& EmbeddingAdapter::prompt_profile() const noexcept { return prompt_profile_; }

int32_t EmbeddingAdapter::effective_dimension() const {
    const int32_t raw_dimension = dimension();
    if (prompt_profile_.mrl_dimension > 0 &&
        (raw_dimension <= 0 || prompt_profile_.mrl_dimension <= raw_dimension)) {
        return prompt_profile_.mrl_dimension;
    }
    return raw_dimension;
}

EmbeddingIdentityInfo EmbeddingAdapter::effective_identity() const {
    EmbeddingIdentityInfo info = identity();
    info.document_prompt_template = prompt_profile_.document_template;
    info.empty_title_fallback = prompt_profile_.empty_title_fallback;
    info.mrl_dimension = prompt_profile_.mrl_dimension;
    if (prompt_profile_.mrl_dimension > 0 &&
        (info.dimension <= 0 || prompt_profile_.mrl_dimension <= info.dimension)) {
        info.dimension = prompt_profile_.mrl_dimension;
    }
    return info;
}

std::vector<float> EmbeddingAdapter::embed_document(const std::string& text, const std::string& title) {
    return prompt_profile_.apply_mrl(embed(prompt_profile_.format_document(text, title)));
}

std::vector<std::vector<float>> EmbeddingAdapter::embed_document_batch(
        const std::vector<DocumentEmbedInput>& items) {
    std::vector<std::string> formatted;
    formatted.reserve(items.size());
    for (const auto& item : items) formatted.push_back(prompt_profile_.format_document(item.text, item.title));
    auto vectors = embed_batch(formatted);
    for (auto& vector : vectors) vector = prompt_profile_.apply_mrl(vector);
    return vectors;
}

std::vector<float> EmbeddingAdapter::embed_query(const std::string& query, EmbeddingTask task,
                                                 const std::string& custom_instruction) {
    return prompt_profile_.apply_mrl(embed(prompt_profile_.format_query(query, task, custom_instruction)));
}

} // namespace simulacrum::memoria
