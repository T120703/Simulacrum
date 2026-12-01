#include "llama-seed/cli/modes/arg_parser.hpp"
#include "llama-seed/cli/modes/chat_mode.hpp"
#include "llama-seed/cli/modes/oneshot_mode.hpp"
#include "llama-seed/cli/modes/bench_mode.hpp"
#include "llama-seed/cli/modes/bench_full_mode.hpp"
#include "llama-seed/core/application_config.hpp"
#include <iostream>

int main(int argc, char** argv) {
    llamaseed::modes::CliArgs args;
    
    if (!llamaseed::modes::parse_args(argc, argv, args)) {
        llamaseed::modes::print_usage();
        return 1;
    }
    
    if (args.show_help) {
        llamaseed::modes::print_usage();
        return 0;
    }
    
    // Config is loaded in mode functions
    
    switch (args.mode) {
        case llamaseed::modes::RunMode::Chat:
            return llamaseed::modes::run_chat(args);
        case llamaseed::modes::RunMode::OneShot:
            return llamaseed::modes::run_oneshot(args);
        case llamaseed::modes::RunMode::Bench:
            return llamaseed::modes::run_bench(args);
        case llamaseed::modes::RunMode::BenchFull:
            return llamaseed::modes::run_bench_full(args);
    }
    
    return 0;
}