#pragma once

#include "primitive/driver_spi.hpp"

#include <mutex>
#include <string>

namespace simulacrum::machina {

class OpenRknpu2Driver final : public IBackendDriver {
public:
    OpenRknpu2Driver() = default;
    ~OpenRknpu2Driver() override { shutdown(); }
    OpenRknpu2Driver(const OpenRknpu2Driver&) = delete;
    OpenRknpu2Driver& operator=(const OpenRknpu2Driver&) = delete;

    std::string name() const override { return "open_rknpu2"; }
    bool supports(Modality modality) const override { return modality == Modality::Llm; }
    OperationStatus initialize(OptionView global_opts, bool verbose, std::string& err_out) override;
    void update_options(OptionView global_opts, bool verbose) override;
    void shutdown() override;
    OperationStatus validate_model_options(Modality modality, OptionView model_opts,
                                           std::string& err_out) const override;
    Result<std::unique_ptr<IModelInstance>> load_model(
        const ModelConfig& cfg, OptionView backend_model_opts, const MachinaConfig& env_cfg) override;

private:
    mutable std::mutex mutex_;
    bool initialized_ = false;
    bool verbose_ = false;
};

} // namespace simulacrum::machina
