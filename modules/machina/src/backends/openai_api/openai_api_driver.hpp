#pragma once

#include "primitive/driver_spi.hpp"

#include <mutex>
#include <string>

namespace simulacrum::machina {

class OpenAiApiDriver final : public IBackendDriver {
public:
    std::string name() const override { return "openai_api"; }
    bool supports(Modality modality) const override { return modality == Modality::Llm; }
    OperationStatus initialize(OptionView global_opts, bool verbose, std::string& err_out) override;
    void update_options(OptionView global_opts, bool verbose) override;
    void shutdown() override;
    OperationStatus validate_model_options(Modality modality, OptionView model_opts,
                                           std::string& err_out) const override;
    Result<std::unique_ptr<IModelInstance>> load_model(
        const ModelConfig& cfg, OptionView backend_model_opts,
        const MachinaConfig& env_cfg) override;

private:
    std::mutex mutex_;
    bool initialized_ = false;
    bool verbose_ = false;
};

} // namespace simulacrum::machina
