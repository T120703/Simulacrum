#pragma once
#include "memoria/memoria.hpp"
#include <string>
#include <vector>

namespace simulacrum::agent {

struct UtteranceFrame {
    std::string raw_text;
    std::string speech_act = "statement"; // explicit_note | greeting | decline | question | command | statement
    std::string note_payload;
    std::string subject;
    std::string action;
    std::string object;
    std::vector<std::string> clauses;
    bool is_question = false;
    bool is_command = false;
    bool is_explicit_note = false;
    bool is_greeting = false;
    bool is_decline = false;
    bool is_multi_clause = false;
    bool single_clause = true;

    memoria::Json to_json() const;
};

struct UtteranceConfig {
    std::vector<std::string> clause_delimiters;
    std::vector<std::string> clause_connectors;
    std::vector<std::string> explicit_note_prefixes;
    std::vector<std::string> polite_prefixes;
    std::vector<std::string> greeting_words;
    std::vector<std::string> decline_phrases;
    std::vector<std::string> question_words;
    std::vector<std::string> command_verbs;
    std::vector<std::string> subject_pronouns;
    std::vector<std::string> action_verbs;

    static UtteranceConfig defaults();
    static UtteranceConfig from_json(const memoria::Json& j);
};

// Layer 1 deterministic linguistic perception (hybrid fast-path front-end).
class UtteranceAnalyzer {
public:
    explicit UtteranceAnalyzer(UtteranceConfig cfg = UtteranceConfig::defaults());
    UtteranceFrame analyze(const std::string& input) const;
    const UtteranceConfig& config() const { return cfg_; }

private:
    UtteranceConfig cfg_;
};

} // namespace simulacrum::agent
