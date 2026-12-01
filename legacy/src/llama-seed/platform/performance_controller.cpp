#include "llama-seed/platform/performance_controller.hpp"
#include <iostream>
#include <cstring>
#include <cerrno>
#ifdef __linux__
#include <sched.h>
#endif

namespace llamaseed {

PerformanceController::PerformanceController(const CpuTopology& topology)
    : topology_(topology) {}

void PerformanceController::set_cpu_affinity_internal(const std::vector<int>& cores) {
#ifdef __linux__
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    if (cores.empty()) {
        for (int i = 0; i < topology_.total_cores(); i++) {
            CPU_SET(i, &cpuset);
        }
    } else {
        for (int core : cores) {
            if (core >= 0 && core < topology_.total_cores()) {
                CPU_SET(core, &cpuset);
            }
        }
    }
    int result = sched_setaffinity(0, sizeof(cpu_set_t), &cpuset);
    if (result != 0) {
        std::cerr << "[Warning] Failed to set CPU affinity: " 
                  << std::strerror(errno) << "\n";
    }
#else
    (void)cores;
    std::cerr << "[Warning] CPU affinity not supported on this platform\n";
#endif
}

void PerformanceController::apply_auto_affinity() {
    switch (current_mode_) {
        case PerformanceMode::Hybrid:
            current_affinity_config_ = topology_.hybrid_config();
            break;
        case PerformanceMode::Performance:
            current_affinity_config_ = topology_.performance_config();
            break;
        case PerformanceMode::BatterySaver:
            current_affinity_config_ = topology_.battery_saver_config();
            break;
        case PerformanceMode::Balanced:
            current_affinity_config_ = topology_.balanced_config();
            break;
    }
}

void PerformanceController::apply_affinity_for_phase(bool is_prefill) {
    if (current_mode_ != PerformanceMode::Hybrid) {
        set_cpu_affinity_internal(cpu_affinity_);
        return;
    }
    if (is_prefill) {
        set_cpu_affinity_internal(current_affinity_config_.prefill_cores);
    } else {
        set_cpu_affinity_internal(current_affinity_config_.generation_cores);
    }
}

void PerformanceController::set_manual_affinity(const std::vector<int>& cores) {
    cpu_affinity_ = cores;
    set_cpu_affinity_internal(cores);
}

void PerformanceController::reset_affinity() {
    set_cpu_affinity_internal(cpu_affinity_);
}

void PerformanceController::set_mode(PerformanceMode mode,
                                      std::shared_ptr<agent::runtime::LlamaModel> model,
                                      std::unique_ptr<agent::runtime::ExecutionContext>& ctx,
                                      int& current_n_threads) {
    current_mode_ = mode;
    apply_auto_affinity();
    
    cpu_affinity_ = current_affinity_config_.prefill_cores;
    
    int new_threads = current_affinity_config_.prefill_threads;
    if (current_mode_ == PerformanceMode::Hybrid) {
        new_threads = std::max(current_affinity_config_.prefill_threads,
                               current_affinity_config_.generation_threads);
    }
    
    // Reconfigure context dengan n_threads baru
    if (ctx && model) {
        agent::runtime::ContextConfig ccfg;
        ccfg.n_ctx     = 512;  // FIXME: ambil dari config
        ccfg.n_batch   = 128;
        ccfg.n_threads = new_threads;
        ccfg.chat_tmpl_cfg.enable_thinking  = false;
        ccfg.chat_tmpl_cfg.reasoning_format = "none";
        
        agent::runtime::SamplerConfig scfg;
        scfg.mode            = agent::runtime::SamplerConfig::Mode::Standard;
        scfg.temperature     = 0.7f;
        scfg.top_p           = 0.95f;
        scfg.top_k           = 40;
        scfg.min_p           = 0.10f;
        scfg.penalty_last_n  = 128;
        scfg.penalty_repeat  = 1.50f;
        scfg.penalty_freq    = 0.60f;
        scfg.penalty_present = 0.50f;
        
        agent::runtime::GenerationConfig gcfg;
        gcfg.grace_tokens            = 100;
        gcfg.max_token_repeat_streak = 4;
        
        ctx->reconfigure(model, ccfg, scfg, gcfg, ccfg.chat_tmpl_cfg);
    }
    
    current_n_threads = new_threads;
    set_cpu_affinity_internal(cpu_affinity_);
    
    std::cout << "[Performance Mode] " << performance_mode_name(mode) 
              << " (topology: " << topology_.topology_signature() 
              << ", threads: " << new_threads << ")\n";
}

} // namespace llamaseed