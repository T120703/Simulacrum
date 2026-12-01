// src/llama-seed/modes/bench_mode.hpp
#pragma once
#include "llama-seed/cli/modes/arg_parser.hpp"

namespace llamaseed::modes {

// Jalankan benchmark, cetak JSON ke stdout, exit
int run_bench(const CliArgs& args);

} // namespace llamaseed::modes