#pragma once

#include "machina/status.hpp"
#include "llama.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::machina {

struct LlamaModelLoadOptions {
    std::string model_path;
    int32_t n_gpu_layers = 0;
    int32_t main_gpu = 0;
    std::string split_mode = "none";
    std::string load_mode = "auto";
    std::string lazy_mode = "auto";
    bool check_tensors = false;
    bool vocab_only = false;
    bool use_extra_bufts = false;
    bool no_host = false;
    bool no_alloc = false;
    bool load_mtp = false;
};

class LlamaModel {
public:
    static Result<std::shared_ptr<LlamaModel>> load_from_file(const LlamaModelLoadOptions& opts);
    ~LlamaModel();
    LlamaModel(const LlamaModel&) = delete;
    LlamaModel& operator=(const LlamaModel&) = delete;
    llama_model* raw() const noexcept { return model_; }
    const std::string& path() const noexcept { return path_; }
    std::string metadata(const std::string& key) const;
    int32_t n_vocab() const;
    int32_t n_ctx_train() const;
    int32_t n_embd_out() const;
    std::string chat_template() const;

private:
    LlamaModel(llama_model* model, std::string path);
    llama_model* model_ = nullptr;
    std::string path_;
};

class LlamaModelStore {
public:
    static std::string make_pool_key(const LlamaModelLoadOptions& opts);
    static Result<std::shared_ptr<LlamaModel>> acquire(const LlamaModelLoadOptions& opts);
    static void release_unused();
    static size_t loaded_model_count();
    static std::vector<std::string> loaded_model_paths();
private:
    LlamaModelStore() = delete;
};

} // namespace simulacrum::machina
