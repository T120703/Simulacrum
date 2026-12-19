#pragma once
#include "primitive/driver_spi.hpp"
#include <string>
namespace simulacrum::machina {
struct SherpaSttOptions {
    std::string model_type = "whisper", model_dir, encoder_path, decoder_path, joiner_path;
    std::string tokens_path, vad_model_path, provider = "cpu";
};
Result<std::unique_ptr<IModelInstance>> create_sherpa_stt_instance(
    const ModelConfig& cfg, const SherpaSttOptions& opts, bool verbose);
} // namespace simulacrum::machina
