#include "llama-seed/profiling/device_profiler.hpp"
#include "llama-seed/profiling/bench_report.hpp"
#include "llama-seed/profiling/device_profile.hpp"
#include "llama-seed/platform/system_info.hpp"
#include <chrono>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <thread>
#include <algorithm>
#include <ctime>
#include <iostream>
#include <cstdlib>

namespace llamaseed {

// =============================================================================
// DeviceCapabilityReport::to_json()
// =============================================================================
std::string DeviceCapabilityReport::to_json() const {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2);
    oss << "{\n";
    oss << "  \"version\": \"2.0\",\n";
    oss << "  \"timestamp\": \"" << timestamp << "\",\n";
    
    oss << "  \"device\": {\n"
        << "    \"ram_total_mib\": "     << (ram_total_kb / 1024) << ",\n"
        << "    \"ram_available_mib\": " << (ram_available_kb / 1024) << ",\n"
        << "    \"cpu_cores\": "         << cpu_cores << ",\n"
        << "    \"thermal_zones\": "     << (thermal_zones_available ? "true" : "false") << "\n"
        << "  },\n";
    
    oss << "  \"cold_start\": {\n"
        << "    \"prefill_ms\": "    << cold_start_prefill_ms << ",\n"
        << "    \"ttft_ms\": "       << cold_start_ttft_ms << ",\n"
        << "    \"gen_tps\": "       << cold_start_gen_tps << ",\n"
        << "    \"peak_rss_mib\": "  << (cold_start_peak_rss_kb / 1024) << "\n"
        << "  },\n";
    
    oss << "  \"ctx_sweep\": [\n";
    for (size_t i = 0; i < ctx_sweep.size(); i++) {
        oss << "    {\"n_ctx\": "        << ctx_sweep[i].n_ctx
            << ", \"peak_rss_mib\": "    << (ctx_sweep[i].peak_rss_kb / 1024)
            << ", \"gen_tps\": "         << ctx_sweep[i].gen_tps << "}";
        if (i < ctx_sweep.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << "  ],\n";
    oss << "  \"recommended_n_ctx\": " << recommended_n_ctx << ",\n";
    
    oss << "  \"threads_sweep\": [\n";
    for (size_t i = 0; i < threads_sweep.size(); i++) {
        oss << "    {\"n_threads\": " << threads_sweep[i].n_threads
            << ", \"gen_tps\": "      << threads_sweep[i].gen_tps << "}";
        if (i < threads_sweep.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << "  ],\n";
    oss << "  \"recommended_n_threads\": " << recommended_n_threads << ",\n";
    
    oss << "  \"ux_metrics\": {\n"
        << "    \"ttft_short_ms\": " << ttft_short_ms << ",\n"
        << "    \"ttft_long_ms\": "  << ttft_long_ms  << "\n"
        << "  },\n";
    
    oss << "  \"memory\": {\n"
        << "    \"leak_detected\": " << (memory_leak_detected ? "true" : "false") << ",\n"
        << "    \"rss_start_mib\": " << (rss_start_kb / 1024) << ",\n"
        << "    \"rss_end_mib\": "   << (rss_end_kb / 1024)   << "\n"
        << "  },\n";
    
    oss << "  \"thermal\": {\n"
        << "    \"throttling_detected\": " << (thermal_throttling_detected ? "true" : "false") << ",\n"
        << "    \"degradation_percent\": " << gen_tps_degradation_percent << "\n"
        << "  },\n";
    
    oss << "  \"warnings\": [\n";
    for (size_t i = 0; i < warnings.size(); i++) {
        oss << "    \"" << warnings[i] << "\"";
        if (i < warnings.size() - 1) oss << ",";
        oss << "\n";
    }
    oss << "  ]\n";
    oss << "}\n";
    return oss.str();
}

// =============================================================================
// DeviceProfiler class
// =============================================================================
DeviceProfiler::DeviceProfiler(std::shared_ptr<agent::runtime::LlamaModel> model,
                                std::unique_ptr<agent::runtime::ExecutionContext>& ctx)
    : model_(std::move(model)), ctx_(ctx) {}

BenchReport DeviceProfiler::run_single_bench(const std::string& prompt, 
                                              int n_ctx, int n_threads, 
                                              int max_tokens) {
    agent::runtime::ContextConfig ccfg;
    ccfg.n_ctx     = n_ctx;
    ccfg.n_batch   = 128;
    ccfg.n_threads = n_threads;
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
    
    ctx_->reconfigure(model_, ccfg, scfg, gcfg, ccfg.chat_tmpl_cfg);
    
    BenchReport r;
    auto toks = model_->tokenize(prompt, false, true);
    r.prompt_tokens = toks.size();
    
    ctx_->clear_kv();
    ctx_->decode_tokens(toks, 0);
    r.prefill_ms = ctx_->get_last_decode_time_ms();
    r.decode_tps = (r.prefill_ms > 0) 
        ? (r.prompt_tokens / (r.prefill_ms / 1000.0)) 
        : 0.0;
    
    auto t_gen_start = std::chrono::steady_clock::now();
    bool first_token_seen = false;
    auto on_token = [&](const std::string& piece) {
        if (!first_token_seen) {
            auto t_first = std::chrono::steady_clock::now();
            r.ttft_ms = std::chrono::duration<double, std::milli>(
                t_first - t_gen_start).count();
            first_token_seen = true;
        }
    };
    
    agent::runtime::ExecutionMetrics metrics{};
    ctx_->generate(max_tokens, {}, on_token, nullptr, &metrics, true);
    
    r.gen_tokens  = metrics.gen_tokens;
    r.gen_tps     = metrics.generation_tps;
    r.peak_rss_kb = ::llamaseed::sys::get_process_rss_kb();
    
    return r;
}

DeviceCapabilityReport DeviceProfiler::run_test(bool quick_mode) {
    DeviceCapabilityReport report;
    int runs_per_test = quick_mode ? 2 : 5;
    
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    std::ostringstream ts;
    ts << std::put_time(std::gmtime(&time_t), "%Y-%m-%dT%H:%M:%SZ");
    report.timestamp = ts.str();
    
    std::cout << "[DeviceCapability] Starting test (mode: " 
              << (quick_mode ? "quick" : "full") << ")\n";
    
    // TASK 1: Environment Baseline
    std::cout << "[Task 1] Environment baseline...\n";
    std::ifstream meminfo("/proc/meminfo");
    if (meminfo.is_open()) {
        std::string line;
        while (std::getline(meminfo, line)) {
            if (line.rfind("MemTotal:", 0) == 0) {
                std::istringstream iss(line.substr(9));
                iss >> report.ram_total_kb;
            }
        }
    }
    report.ram_available_kb = ::llamaseed::sys::get_available_ram_kb();
    report.cpu_cores = ::llamaseed::sys::get_cpu_core_count();
    report.thermal_zones_available = ::llamaseed::sys::has_thermal_zones();
    
    if (report.ram_available_kb < 1000000) {
        report.warnings.push_back("RAM available < 1GB - device might be under pressure");
    }
    if (!report.thermal_zones_available) {
        report.warnings.push_back("Thermal zones not available - thermal monitoring disabled");
    }
    
    // TASK 2-7 (sama seperti sebelumnya, panggil run_single_bench)
    // ... (kode lengkap sama seperti file device_profile.cpp lama)
    
    return report;
}

} // namespace llamaseed