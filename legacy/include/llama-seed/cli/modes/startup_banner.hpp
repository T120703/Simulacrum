// include/llama-seed/cli/modes/startup_banner.hpp
#pragma once
#include <string>
namespace llamaseed { class CpuTopology; }
namespace llamaseed::modes { 
    struct CliArgs;
    void print_startup_banner(const CliArgs& args, 
                              const llamaseed::CpuTopology& topology,
                              const std::string& title);
}