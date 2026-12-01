#include "llama-seed/profiling/benchmark.hpp"
#include "llama-seed/profiling/bench_report.hpp"
#include <chrono>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <atomic>
#include <cstdlib>
#include <unistd.h>
#ifdef __linux__
#include <sys/mman.h>
#include <sys/sysinfo.h>
#endif

namespace llamaseed {

// =============================================================================
// BenchReport::to_json()
// =============================================================================
std::string BenchReport::to_json() const {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3);
    oss << "{\n"
        << "  \"model_path\": \"" << model_path << "\",\n"
        << "  \"model_load_ms\": "  << model_load_ms   << ",\n"
        << "  \"context_init_ms\": "<< context_init_ms << ",\n"
        << "  \"prefill_ms\": "     << prefill_ms      << ",\n"
        << "  \"ttft_ms\": "        << ttft_ms         << ",\n"
        << "  \"decode_tps\": "     << decode_tps      << ",\n"
        << "  \"gen_tps\": "        << gen_tps         << ",\n"
        << "  \"prompt_tokens\": "  << prompt_tokens   << ",\n"
        << "  \"gen_tokens\": "     << gen_tokens      << ",\n"
        << "  \"peak_rss_kb\": "    << peak_rss_kb     << "\n"
        << "}";
    return oss.str();
}

// =============================================================================
// Benchmark class
// =============================================================================
Benchmark::Benchmark(std::shared_ptr<agent::runtime::LlamaModel> model,
                     std::unique_ptr<agent::runtime::ExecutionContext>& ctx)
    : model_(std::move(model)), ctx_(ctx) {}

void Benchmark::flush_cpu_cache() {
#ifdef __linux__
    constexpr size_t CACHE_FLUSH_SIZE = 16 * 1024 * 1024;
    constexpr size_t CACHE_LINE = 64;
    void* buffer = mmap(nullptr, CACHE_FLUSH_SIZE,
                        PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS,
                        -1, 0);
    if (buffer != MAP_FAILED) {
        volatile char* p = static_cast<volatile char*>(buffer);
        for (size_t i = 0; i < CACHE_FLUSH_SIZE; i += CACHE_LINE) {
            p[i] = static_cast<char>(i & 0xFF);
        }
        volatile size_t checksum = 0;
        for (size_t i = 0; i < CACHE_FLUSH_SIZE; i += CACHE_LINE) {
            checksum += p[i];
        }
        (void)checksum;
        munmap(buffer, CACHE_FLUSH_SIZE);
    }
    std::atomic_thread_fence(std::memory_order_seq_cst);
    __sync_synchronize();
#else
    std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

void Benchmark::flush_memory() {
#ifdef __linux__
    sync();
    {
        std::ofstream f("/proc/sys/vm/drop_caches");
        if (f.is_open()) {
            f << "3\n";
            f.flush();
        }
    }
    {
        std::ofstream f("/proc/sys/vm/compact_memory");
        if (f.is_open()) {
            f << "1\n";
            f.flush();
        }
    }
    flush_cpu_cache();
    usleep(50000);
#else
    flush_cpu_cache();
#endif
}

BenchReport Benchmark::run(const std::string& prompt, 
                            int max_tokens,
                            BenchMode mode) {
    BenchReport r;
    if (mode == BenchMode::Cold) {
        flush_memory();
    }
    
    auto toks = model_->tokenize(prompt, false, true);
    r.prompt_tokens = toks.size();
    
    auto t_prefill_start = std::chrono::steady_clock::now();
    ctx_->clear_kv();
    ctx_->decode_tokens(toks, 0);
    auto t_prefill_end = std::chrono::steady_clock::now();
    
    r.prefill_ms = std::chrono::duration<double, std::milli>(
        t_prefill_end - t_prefill_start).count();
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
    
    r.gen_tokens = metrics.gen_tokens;
    r.gen_tps    = metrics.generation_tps;
    
    std::ifstream f("/proc/self/status");
    if (f.is_open()) {
        std::string line;
        while (std::getline(f, line)) {
            if (line.rfind("VmRSS:", 0) == 0) {
                std::istringstream iss(line.substr(6));
                iss >> r.peak_rss_kb;
                break;
            }
        }
    }
    
    return r;
}

} // namespace llamaseed