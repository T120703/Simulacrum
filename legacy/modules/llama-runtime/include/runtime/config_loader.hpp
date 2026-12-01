#pragma once

#include "runtime/config.hpp"

#include <stdexcept>
#include <string>

namespace agent::runtime {

struct RuntimeConfig {
    BackendConfig backend;
    ModelConfig model;
    ContextConfig context;
    SamplerConfig sampler;
};

// Reads the supported runtime settings from a JSON file. Missing fields keep
// the defaults from the corresponding configuration structs.
RuntimeConfig load_runtime_config(const std::string& path);

} // namespace agent::runtime
