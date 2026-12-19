#pragma once
#include "primitive/driver_spi.hpp"
#include <string>
namespace simulacrum::machina {
struct SherpaTtsOptions {
    std::string model_type = "vits", tokens_path, lexicon_path, data_dir, voices_path, vocoder_path;
    float noise_scale = 0.667f, noise_scale_w = 0.8f, length_scale = 1.0f;
    std::string provider = "cpu";
};
Result<std::unique_ptr<IModelInstance>> create_sherpa_tts_instance(
    const ModelConfig& cfg, const SherpaTtsOptions& opts, bool verbose);
} // namespace simulacrum::machina
