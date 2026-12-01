#include "model/tokenizer.hpp"

#include "llama.h"

#include <vector>
#include <string>

namespace simulacrum::engine {

Tokenizer::Tokenizer(std::shared_ptr<Model> model) : model_(std::move(model)) {}

std::vector<int32_t> Tokenizer::tokenize(const std::string& text, bool add_special, bool parse_special) const {
    if (!model_ || !model_->raw()) return {};
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    int32_t n = -llama_tokenize(vocab, text.c_str(), text.size(), nullptr, 0, add_special, parse_special);
    if (n <= 0) return {};
    std::vector<llama_token> toks(n);
    llama_tokenize(vocab, text.c_str(), text.size(), toks.data(), toks.size(), add_special, parse_special);
    std::vector<int32_t> out(toks.begin(), toks.end());
    return out;
}

std::string Tokenizer::detokenize(const std::vector<int32_t>& tokens, bool remove_special) const {
    if (!model_ || !model_->raw()) return {};
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    if (!vocab) return {};
    const int32_t n_vocab = llama_vocab_n_tokens(vocab);

    std::string out;
    std::string scratch;
    for (int32_t t : tokens) {
        if (t < 0 || t >= n_vocab) continue;
        char buf[256];
        int n = llama_token_to_piece(vocab, t, buf, sizeof(buf), 0, remove_special);
        if (n >= 0) {
            out.append(buf, static_cast<size_t>(n));
        } else {
            const int32_t needed = -n;
            if (needed > 0 && needed <= 1024 * 1024) {
                scratch.assign(static_cast<size_t>(needed), '\0');
                int n2 = llama_token_to_piece(vocab, t, scratch.data(), needed, 0, remove_special);
                if (n2 > 0) out.append(scratch.data(), static_cast<size_t>(n2));
            }
        }
    }
    return out;
}

std::string Tokenizer::token_to_piece(int32_t token) const {
    if (!model_ || !model_->raw() || token < 0) return {};
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    if (!vocab || token >= llama_vocab_n_tokens(vocab)) return {};

    char buf[256];
    int n = llama_token_to_piece(vocab, token, buf, sizeof(buf), 0, false);
    if (n >= 0) {
        return std::string(buf, static_cast<size_t>(n));
    }

    const int32_t needed = -n;
    if (needed <= 0 || needed > 1024 * 1024) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    int n2 = llama_token_to_piece(vocab, token, out.data(), needed, 0, false);
    if (n2 <= 0) return {};
    out.resize(static_cast<size_t>(n2));
    return out;
}

bool Tokenizer::is_eog(int32_t token) const {
    if (!model_ || !model_->raw()) return false;
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    return llama_vocab_is_eog(vocab, token);
}

int32_t Tokenizer::eog_token() const {
    if (!model_ || !model_->raw()) return -1;
    const llama_vocab* vocab = llama_model_get_vocab(model_->raw());
    return llama_vocab_eos(vocab);
}

std::string Tokenizer::apply_chat_template(const std::string& tmpl,
                                           const std::vector<std::pair<std::string,std::string>>& messages,
                                           bool add_assistant) const {
    std::vector<llama_chat_message> msgs;
    msgs.reserve(messages.size());
    for (const auto& m : messages) {
        msgs.push_back({m.first.c_str(), m.second.c_str()});
    }
    std::vector<char> buf(8192);
    int n = llama_chat_apply_template(
        tmpl.c_str(), msgs.data(), msgs.size(), add_assistant,
        buf.data(), static_cast<int32_t>(buf.size()));
    if (n < 0) return {};
    if (static_cast<size_t>(n) > buf.size()) {
        buf.resize(static_cast<size_t>(n));
        n = llama_chat_apply_template(
            tmpl.c_str(), msgs.data(), msgs.size(), add_assistant,
            buf.data(), static_cast<int32_t>(buf.size()));
        if (n < 0) return {};
    }
    return std::string(buf.data(), static_cast<size_t>(n));
}

} // namespace simulacrum::engine
