// src/llama-seed/modes/arg_parser.cpp
#include "llama-seed/cli/modes/arg_parser.hpp"

#include <iostream>
#include <cstdlib>
#include <sstream>

namespace llamaseed::modes {

void print_usage() {
    std::cout <<
        "Usage: llamaseed [options]\n"
        "\n"
        "Modes:\n"
        "  (default)              Interactive chat (ncurses TUI)\n"
        "  --raw                  Interactive chat, show thinking tags\n"
        "  --raw --prompt TEXT    One-shot inference → stdout → exit\n"
        "  --bench                Run single benchmark → JSON → exit\n"
        "  --bench-full           Run full device capability test → JSON → exit\n"
        "\n"
        "Model & Prompt:\n"
        "  -m, --model PATH       Model path\n"
        "  -p, --prompt TEXT      Prompt for one-shot / bench mode\n"
        "\n"
        "Runtime Overrides:\n"
        "      --ctx N            Override context size\n"
        "      --threads N        Override thread count\n"
        "\n"
        "Performance Modes:\n"
        "      --mode MODE        hybrid|performance|battery|balanced (default: hybrid)\n"
        "      --cpu-affinity LIST  Manual CPU affinity (e.g., 0,1,2,3,4,5)\n"
        "\n"
        "Benchmark Options:\n"
        "      --cold             Cold benchmark: flush cache tiap run (default)\n"
        "      --warm             Warm benchmark: cache retained\n"
        "      --quick            Quick mode for --bench-full\n"
        "\n"
        "Other:\n"
        "  -h, --help             Show this help\n";
}

bool parse_args(int argc, char** argv, CliArgs& out) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        
        auto needs_value = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "[Error] Flag " << flag << " butuh value\n";
                return "";
            }
            return argv[++i];
        };
        
        if (arg == "--raw" || arg == "-r") {
            out.raw_mode = true;
        }
        else if (arg == "--bench") {
            out.mode = RunMode::Bench;
        }
        else if (arg == "--bench-full") {
            out.mode = RunMode::BenchFull;
        }
        else if (arg == "--quick") {
            out.bench_quick = true;
        }
        else if (arg == "--cold") {
            out.bench_mode = llamaseed::BenchMode::Cold;
        }
        else if (arg == "--warm") {
            out.bench_mode = llamaseed::BenchMode::Warm;
        }
        else if (arg == "--config") {
            auto v = needs_value("--config");
            if (v.empty()) return false;
            out.config_path = v;
        }
        else if (arg == "--ctx") {
            auto v = needs_value("--ctx");
            if (v.empty()) return false;
            try {
                out.ctx_override = std::stoi(v);
                if (out.ctx_override <= 0) {
                    std::cerr << "[Error] --ctx harus > 0\n";
                    return false;
                }
            } catch (...) {
                std::cerr << "[Error] --ctx butuh angka integer\n";
                return false;
            }
        }
        else if (arg == "--threads") {
            auto v = needs_value("--threads");
            if (v.empty()) return false;
            try {
                out.threads_override = std::stoi(v);
                if (out.threads_override <= 0 || out.threads_override > 32) {
                    std::cerr << "[Error] --threads harus 1-32\n";
                    return false;
                }
            } catch (...) {
                std::cerr << "[Error] --threads butuh angka integer\n";
                return false;
            }
        }
        else if (arg == "--mode") {
            auto v = needs_value("--mode");
            if (v.empty()) return false;
            
            if (v == "hybrid") {
                out.perf_mode = llamaseed::PerformanceMode::Hybrid;
            } else if (v == "performance") {
                out.perf_mode = llamaseed::PerformanceMode::Performance;
            } else if (v == "battery") {
                out.perf_mode = llamaseed::PerformanceMode::BatterySaver;
            } else if (v == "balanced") {
                out.perf_mode = llamaseed::PerformanceMode::Balanced;
            } else {
                std::cerr << "[Error] Unknown mode: " << v << "\n";
                return false;
            }
        }
        else if (arg == "--cpu-affinity") {
            auto v = needs_value("--cpu-affinity");
            if (v.empty()) return false;
            
            std::istringstream iss(v);
            std::string token;
            out.cpu_affinity.clear();
            
            while (std::getline(iss, token, ',')) {
                try {
                    int core = std::stoi(token);
                    if (core < 0 || core > 31) {
                        std::cerr << "[Error] CPU core harus 0-31\n";
                        return false;
                    }
                    out.cpu_affinity.push_back(core);
                } catch (...) {
                    std::cerr << "[Error] Invalid core ID: " << token << "\n";
                    return false;
                }
            }
        }
        else if (arg == "--model" || arg == "-m") {
            auto v = needs_value("--model");
            if (v.empty()) return false;
            out.model_path = v;
        }
        else if (arg == "--prompt" || arg == "-p") {
            auto v = needs_value("--prompt");
            if (v.empty()) return false;
            out.prompt = v;
        }
        else if (arg == "--help" || arg == "-h") {
            out.show_help = true;
        }
        else {
            std::cerr << "[Error] Unknown flag: " << arg << "\n";
            return false;
        }
    }
    
    if (!out.prompt.empty() && 
        out.mode != RunMode::Bench && 
        out.mode != RunMode::BenchFull) {
        if (!out.raw_mode) {
            std::cerr << "[Error] --prompt hanya valid dengan --raw, --bench, atau --bench-full\n";
            return false;
        }
        out.mode = RunMode::OneShot;
    }
    
    return true;
}

} // namespace llamaseed::modes