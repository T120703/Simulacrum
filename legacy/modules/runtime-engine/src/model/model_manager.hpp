#pragma once

#include "backend/backend_manager.hpp"

#include "llama.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct llama_model;

namespace simulacrum::engine {

struct ModelConfig {
    std::string   model_path;
    int32_t       n_gpu_layers      = 0;
    std::string   load_mode         = "auto";
    int32_t       main_gpu          = 0;
    bool          check_tensors     = false;
    bool          vocab_only        = false;
    bool          no_host           = false;
    bool          no_alloc          = false;
    std::vector<float> tensor_split;
    // parity additions
    std::string   split_mode        = "none";
    std::string   lazy_mode         = "auto";
    bool          use_extra_bufts   = false;
    bool          load_mtp          = false;
};

class Model {
public:
    static std::shared_ptr<Model> load_from_file(const ModelConfig& cfg);
    ~Model();

    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    llama_model* raw() const { return model_; }
    const std::string& path() const { return path_; }

    // metadata
    std::string metadata(const std::string& key) const;
    int32_t n_vocab() const;
    int32_t n_ctx_train() const;
    std::string chat_template() const {
    if (!model_) return {};
    const char* t = llama_model_chat_template(model_, nullptr);
    return t ? std::string(t) : std::string{};
}

private:
    explicit Model(llama_model* m, std::string path);
    llama_model* model_;
    std::string path_;
};

class ModelManager {
public:
    static std::shared_ptr<Model> acquire(const ModelConfig& cfg);
    static void release_unused();
    static size_t loaded_model_count();
    static std::vector<std::string> loaded_model_paths();
private:
    ModelManager() = delete;
};

} // namespace simulacrum::engine
