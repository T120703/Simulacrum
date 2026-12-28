#pragma once
#include "contextus/runtime.hpp"

namespace simulacrum::contextus {
IntentPipeline make_discretio(memoria::MemoriaStore&, const memoria::EmbeddingIdentityInfo&,
                              const IntentPipelineConfig&,
                              const std::string& output_pack, const std::string& positive_template);
}
