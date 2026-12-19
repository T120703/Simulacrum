#pragma once

#include "model/model_manager.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::engine {

class Tokenizer {
public:
    explicit Tokenizer(std::shared_ptr<Model> model);
    ~Tokenizer() = default;

    std::vector<int32_t> tokenize(const std::string& text, bool add_special = true, bool parse_special = true) const;
    std::string detokenize(const std::vector<int32_t>& tokens, bool remove_special = false) const;
    std::string token_to_piece(int32_t token) const;

    bool is_eog(int32_t token) const;
    int32_t eog_token() const;

    // chat template
    std::string apply_chat_template(const std::string& tmpl, const std::vector<std::pair<std::string,std::string>>& messages, bool add_assistant) const;

private:
    std::shared_ptr<Model> model_;
};

} // namespace simulacrum::engine
