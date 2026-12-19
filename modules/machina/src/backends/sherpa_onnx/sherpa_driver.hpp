#pragma once

#include "primitive/driver_spi.hpp"

#include <mutex>
#include <string>

namespace simulacrum::machina {

class SherpaDriver final : public IBackendDriver {
public:
    SherpaDriver() = default;
    ~SherpaDriver() override { shutdown(); }
    SherpaDriver(const SherpaDriver&) = delete;
    SherpaDriver& operator=(const SherpaDriver&) = delete;

    std::string name() const override { return "sherpa_onnx"; }
    bool supports(Modality modality) const override { return modality == Modality::Stt || modality == Modality::Tts; }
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
    std::string default_provider_ = "cpu";
};

} // namespace simulacrum::machina
