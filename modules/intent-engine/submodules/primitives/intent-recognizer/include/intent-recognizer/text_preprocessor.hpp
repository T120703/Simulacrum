#pragma once
#include "intent-recognizer/intent_types.hpp"
#include <cstddef>
#include <string>
#include <vector>

namespace simulacrum::intent {

struct ClauseSplitConfig {
    bool                     enabled           = false;
    std::vector<std::string> delimiters        = {";", ".", "?", "!", "\n", ","};
    std::vector<std::string> connectors;
    size_t                   min_clause_chars  = 2;
    size_t                   max_clauses       = 6;
    bool                     include_full_text = true;
};

struct MultiQuestionConfig {
    bool                     enabled = false;
    std::vector<std::string> question_markers;
    std::vector<std::string> split_conjunctions;
    std::vector<std::string> strip_leading_conjunctions;
    bool                     evaluate_per_unit = true;
};

struct CueRule {
    std::string              key;
    std::string              value;
    std::vector<std::string> patterns;
    bool                     strip_from_clause = false;
};

struct PreprocessingConfig {
    ClauseSplitConfig    clause_split;
    MultiQuestionConfig  multi_question;
    std::vector<CueRule> cues;
};

// Pre-filter Tahap 1 untuk bahasa berspasi: memecah kalimat majemuk menjadi
// klausa-klausa serta mengekstrak & opsional membersihkan cue (actor/time/style).
class TextPreprocessor {
public:
    explicit TextPreprocessor(const PreprocessingConfig& cfg);
    std::vector<ClauseInfo> process(const std::string& text) const;

private:
    PreprocessingConfig cfg_;
};

} // namespace simulacrum::intent
