#pragma once

#include "backends/llama_cpp/llama_backend_lifecycle.hpp"
#include "primitive/driver_spi.hpp"

#include <mutex>
#include <string>

namespace simulacrum::machina {

class LlamaDriver final : public IBackendDriver {
public:
    LlamaDriver() = default;
    ~LlamaDriver() override { shutdown(); }
    LlamaDriver(const LlamaDriver&) = delete;
    LlamaDriver& operator=(const LlamaDriver&) = delete;
    std::string name() const override { return "llama_cpp"; }
    bool supports(Modality modality) const override {
        return modality == Modality::Llm || modality == Modality::Embedding;
    }
    OperationStatus initialize(OptionView global_opts, bool verbose, std::string& err_out) override;
    void update_options(OptionView global_opts, bool verbose) override;
    void shutdown() override;
    OperationStatus validate_model_options(Modality modality, OptionView model_opts,
                                           std::string& err_out) const override;
    Result<std::unique_ptr<IModelInstance>> load_model(
        const ModelConfig& cfg, OptionView backend_model_opts,
        const MachinaConfig& env_cfg) override;
private:
    mutable std::mutex mutex_;
    bool initialized_ = false;
    bool verbose_ = false;
    LlamaGlobalOptions global_opts_;
};

} // namespace simulacrum::machina
