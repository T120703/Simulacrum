#pragma once
#include "llama-seed/profiling/device_profile.hpp"
#include "llama-seed/profiling/bench_report.hpp"
#include "runtime/context.hpp"
#include "runtime/model.hpp"
#include <memory>

namespace llamaseed {

class DeviceProfiler {
public:
    DeviceProfiler(std::shared_ptr<agent::runtime::LlamaModel> model,
                   std::unique_ptr<agent::runtime::ExecutionContext>& ctx);
    DeviceCapabilityReport run_test(bool quick_mode);
private:
    BenchReport run_single_bench(const std::string& prompt, int n_ctx, int n_threads, int max_tokens = 64);
    std::shared_ptr<agent::runtime::LlamaModel> model_;
    std::unique_ptr<agent::runtime::ExecutionContext>& ctx_;
};

} // namespace llamaseed
