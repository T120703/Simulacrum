// src/llama-seed/modes/oneshot_mode.hpp
#pragma once
#include "llama-seed/cli/modes/arg_parser.hpp"

namespace llamaseed::modes {

// Jalankan one-shot inference: prompt → stdout → exit
int run_oneshot(const CliArgs& args);

} // namespace llamaseed::modes