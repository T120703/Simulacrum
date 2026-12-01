#pragma once
#include "llama-seed/profiling/bench_report.hpp"
#include "llama-seed/profiling/bench_config.hpp"
#include "runtime/context.hpp"
#include "runtime/model.hpp"
#include <memory>
#include <string>

namespace llamaseed {

class Benchmark {
public:
    Benchmark(std::shared_ptr<agent::runtime::LlamaModel> model,
              std::unique_ptr<agent::runtime::ExecutionContext>& ctx);

    BenchReport run(const std::string& prompt,
                    int max_tokens,
                    BenchMode mode);

    static void flush_memory();
    static void flush_cpu_cache();

private:
    std::shared_ptr<agent::runtime::LlamaModel> model_;
    std::unique_ptr<agent::runtime::ExecutionContext>& ctx_;
};

} // namespace llamaseed