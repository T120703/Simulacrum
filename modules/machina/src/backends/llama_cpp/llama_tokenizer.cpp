#include "backends/llama_cpp/llama_tokenizer.hpp"

#include <limits>
#include <utility>

namespace simulacrum::machina {
LlamaTokenizer::LlamaTokenizer(std::shared_ptr<LlamaModel> model) : model_(std::move(model)) {}
std::vector<int32_t> LlamaTokenizer::tokenize(const std::string& text, bool add_special, bool parse_special) const {
    if (!model_ || !model_->raw() || text.empty() || text.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max())) return {};
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    if (!vocab) return {};
    const int32_t probe = llama_tokenize(vocab, text.data(), static_cast<int32_t>(text.size()), nullptr, 0, add_special, parse_special);
    if (probe >= 0 || probe == std::numeric_limits<int32_t>::min()) return {};
    std::vector<llama_token> tokens(static_cast<size_t>(-probe));
    const int32_t actual = llama_tokenize(vocab, text.data(), static_cast<int32_t>(text.size()), tokens.data(), static_cast<int32_t>(tokens.size()), add_special, parse_special);
    if (actual < 0) return {};
    tokens.resize(static_cast<size_t>(actual));
    return {tokens.begin(), tokens.end()};
}
std::string LlamaTokenizer::detokenize(const std::vector<int32_t>& tokens, bool remove_special) const {
    std::string out;
    if (!model_ || !model_->raw()) return out;
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    if (!vocab) return out;
    const int32_t count = llama_vocab_n_tokens(vocab);
    for (const int32_t token : tokens) {
        if (token < 0 || token >= count) continue;
        char buffer[256];
        int32_t size = llama_token_to_piece(vocab, static_cast<llama_token>(token), buffer, sizeof(buffer), 0, !remove_special);
        if (size >= 0) out.append(buffer, static_cast<size_t>(size));
        else if (size != std::numeric_limits<int32_t>::min()) {
            std::string piece(static_cast<size_t>(-size), '\0');
            size = llama_token_to_piece(vocab, static_cast<llama_token>(token), piece.data(), static_cast<int32_t>(piece.size()), 0, !remove_special);
            if (size > 0) out.append(piece.data(), static_cast<size_t>(size));
        }
    }
    return out;
}
std::string LlamaTokenizer::token_to_piece(int32_t token) const {
    if (!model_ || !model_->raw() || token < 0) return {};
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    if (!vocab || token >= llama_vocab_n_tokens(vocab)) return {};
    char buffer[256];
    int32_t size = llama_token_to_piece(vocab, static_cast<llama_token>(token), buffer, sizeof(buffer), 0, false);
    if (size >= 0) return {buffer, static_cast<size_t>(size)};
    if (size == std::numeric_limits<int32_t>::min()) return {};
    std::string piece(static_cast<size_t>(-size), '\0');
    size = llama_token_to_piece(vocab, static_cast<llama_token>(token), piece.data(), static_cast<int32_t>(piece.size()), 0, false);
    if (size <= 0) return {};
    piece.resize(static_cast<size_t>(size));
    return piece;
}
bool LlamaTokenizer::is_eog(int32_t token) const {
    if (!model_ || !model_->raw() || token < 0) return false;
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    return vocab && llama_vocab_is_eog(vocab, static_cast<llama_token>(token));
}
int32_t LlamaTokenizer::eog_token() const {
    if (!model_ || !model_->raw()) return -1;
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    return vocab ? static_cast<int32_t>(llama_vocab_eos(vocab)) : -1;
}
} // namespace simulacrum::machina
