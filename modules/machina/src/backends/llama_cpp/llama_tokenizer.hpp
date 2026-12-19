#pragma once

#include "backends/llama_cpp/llama_model_store.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::machina {

class LlamaTokenizer {
public:
    explicit LlamaTokenizer(std::shared_ptr<LlamaModel> model);
    std::vector<int32_t> tokenize(const std::string& text, bool add_special = true,
                                  bool parse_special = true) const;
    std::string detokenize(const std::vector<int32_t>& tokens,
                           bool remove_special = false) const;
    std::string token_to_piece(int32_t token) const;
    bool is_eog(int32_t token) const;
    int32_t eog_token() const;
private:
    std::shared_ptr<LlamaModel> model_;
};

} // namespace simulacrum::machina
