// src/llama-seed/cli/startup_banner.cpp
#include "llama-seed/cli/modes/startup_banner.hpp"
#include "llama-seed/cli/modes/arg_parser.hpp"
#include "llama-seed/platform/cpu_topology.hpp"
#include "llama-seed/platform/performance_controller.hpp"
#include "llama-seed/profiling/bench_config.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <iomanip>

namespace llamaseed::modes {

void print_startup_banner(const CliArgs& args, 
                          const llamaseed::CpuTopology& topology,
                          const std::string& title) {
    std::cerr << "\n";
    std::cerr << "┌─────────────────────────────────────────────┐\n";
    std::cerr << "│ LlamaSeed v0.5 — " << title;
    
    int pad = 45 - static_cast<int>(title.size());
    for (int i = 0; i < pad; i++) std::cerr << ' ';
    std::cerr << "│\n";
    std::cerr << "└─────────────────────────────────────────────┘\n";
    std::cerr << "\n";
    
    // TOPOLOGY
    std::cerr << "📱 Device Topology: " << topology.topology_signature() 
              << " (" << topology.total_cores() << " cores)\n";
    
    auto little = topology.little_cores();
    auto mid    = topology.mid_cores();
    auto big    = topology.big_cores();
    
    auto print_range = [](const std::string& label, const std::vector<int>& cores) {
        if (cores.empty()) return;
        std::cerr << "   • " << label << " (" << cores.size() << "): CPU ";
        if (cores.size() == 1) {
            std::cerr << cores[0];
        } else if (cores.back() - cores.front() == static_cast<int>(cores.size()) - 1) {
            std::cerr << cores.front() << "-" << cores.back();
        } else {
            for (size_t i = 0; i < cores.size(); i++) {
                std::cerr << cores[i];
                if (i < cores.size() - 1) std::cerr << ",";
            }
        }
        std::cerr << "\n";
    };
    
    print_range("Little cores", little);
    if (!mid.empty()) print_range("Mid    cores", mid);
    if (!big.empty()) print_range("Big    cores", big);
    std::cerr << "\n";
    
    // CONFIGURATION
    std::cerr << "⚙️  Configuration:\n";
    std::cerr << "   • Mode:         " << llamaseed::performance_mode_name(args.perf_mode) << "\n";
    std::cerr << "   • n_ctx:        " 
              << (args.ctx_override > 0 ? std::to_string(args.ctx_override) : "auto") << "\n";
    std::cerr << "   • n_threads:    " 
              << (args.threads_override > 0 ? std::to_string(args.threads_override) : "auto") << "\n";
    
    // CPU Affinity
    if (!args.cpu_affinity.empty()) {
        std::cerr << "   • CPU affinity: CPU ";
        for (size_t i = 0; i < args.cpu_affinity.size(); i++) {
            std::cerr << args.cpu_affinity[i];
            if (i < args.cpu_affinity.size() - 1) std::cerr << ",";
        }
        std::cerr << " (manual)\n";
    } else {
        llamaseed::CpuTopology::AffinityConfig cfg;
        switch (args.perf_mode) {
            case llamaseed::PerformanceMode::Hybrid:
                cfg = topology.hybrid_config();
                std::cerr << "   • Prefill:      CPU ";
                for (size_t i = 0; i < cfg.prefill_cores.size(); i++) {
                    std::cerr << cfg.prefill_cores[i];
                    if (i < cfg.prefill_cores.size() - 1) std::cerr << ",";
                }
                std::cerr << " (fast cores)\n";
                std::cerr << "   • Generation:   CPU ";
                for (size_t i = 0; i < cfg.generation_cores.size(); i++) {
                    std::cerr << cfg.generation_cores[i];
                    if (i < cfg.generation_cores.size() - 1) std::cerr << ",";
                }
                std::cerr << " (efficient cores)\n";
                break;
            case llamaseed::PerformanceMode::Performance:
                cfg = topology.performance_config();
                std::cerr << "   • CPU affinity: CPU ";
                for (size_t i = 0; i < cfg.prefill_cores.size(); i++) {
                    std::cerr << cfg.prefill_cores[i];
                    if (i < cfg.prefill_cores.size() - 1) std::cerr << ",";
                }
                std::cerr << " (fast cores)\n";
                break;
            case llamaseed::PerformanceMode::BatterySaver:
                cfg = topology.battery_saver_config();
                std::cerr << "   • CPU affinity: CPU ";
                for (size_t i = 0; i < cfg.prefill_cores.size(); i++) {
                    std::cerr << cfg.prefill_cores[i];
                    if (i < cfg.prefill_cores.size() - 1) std::cerr << ",";
                }
                std::cerr << " (efficient cores)\n";
                break;
            case llamaseed::PerformanceMode::Balanced:
                std::cerr << "   • CPU affinity: all cores\n";
                break;
        }
    }
    
    // Bench mode info
    std::cerr << "   • Bench mode:   " 
              << llamaseed::bench_mode_name(args.bench_mode);
    if (args.bench_mode == llamaseed::BenchMode::Cold) {
        std::cerr << " (cache flushed)";
    } else {
        std::cerr << " (cache retained)";
    }
    std::cerr << "\n";
}

} // namespace llamaseed::modes