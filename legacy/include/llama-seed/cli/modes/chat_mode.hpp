// src/llama-seed/modes/chat_mode.hpp
#pragma once
#include "llama-seed/cli/modes/arg_parser.hpp"

namespace llamaseed::modes {

// Jalankan interactive chat (normal atau raw, tergantung args.raw_mode)
// Return exit code (0 = sukses, 1 = error)
int run_chat(const CliArgs& args);

} // namespace llamaseed::modes