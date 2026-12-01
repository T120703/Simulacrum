#pragma once
#include "runtime/config.hpp"
#include "llama.h"
#include "chat.h"
#include <memory>
#include <string>
#include <vector>

namespace agent::runtime {

class LlamaModel {
public:
    static std::shared_ptr<LlamaModel> load_from_file(const ModelConfig& config);
    ~LlamaModel();

    LlamaModel(const LlamaModel&) = delete;
    LlamaModel& operator=(const LlamaModel&) = delete;

    // Tokenizer
    std::vector<llama_token> tokenize(const std::string& text, bool add_bos = false, bool parse_special = true) const;
    std::string token_to_piece(llama_token token) const;
    bool is_eog(llama_token token) const;

    // UBAH: apply_template() sekarang terima ChatTemplateConfig
    common_chat_params apply_template(const std::vector<common_chat_msg>& messages,
                                      const std::vector<common_chat_tool>& tools,
                                      const ChatTemplateConfig& tmpl_cfg,
                                      bool add_generation_prompt = true) const;

    // Getters
    llama_model* get() const { return model_; }
    const llama_vocab* vocab() const { return vocab_; }
    const std::string& path() const { return config_.model_path; }
    uint64_t file_size() const { return file_size_; }
    int64_t  mtime() const { return mtime_; }
    const ModelConfig& config() const { return config_; }

private:
    LlamaModel(llama_model* model, ModelConfig config, uint64_t size, int64_t mtime);
    llama_model*               model_ = nullptr;
    const llama_vocab*         vocab_ = nullptr;
    common_chat_templates_ptr  tmpls_;
    ModelConfig                config_;
    uint64_t                   file_size_ = 0;
    int64_t                    mtime_     = 0;
};

} // namespace agent::runtime