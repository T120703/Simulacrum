// src/llama-seed/cli/modes/bench_mode.cpp
#include "llama-seed/cli/modes/bench_mode.hpp"
#include "llama-seed/cli/modes/arg_parser.hpp"
#include "llama-seed/core/config_loader.hpp"
#include "llama-seed/core/application.hpp"
#include "llama-seed/profiling/benchmark.hpp"
#include <iostream>

namespace llamaseed::modes {

int run_bench(const CliArgs& args) {
    try {
        std::string model_path = args.model_path;
        llamaseed::ApplicationConfig cfg_loaded;
        bool has_config = false;
        
        // Load config jika --config disediakan
        if (!args.config_path.empty()) {
            cfg_loaded = llamaseed::load_config_from_json(
                args.config_path, 
                args.ctx_override, 
                args.threads_override
            );
            
            // Validasi config
            std::string validation_error;
            if (!cfg_loaded.validate(validation_error)) {
                std::cerr << "[Fatal] Config validation failed: " << validation_error << "\n";
                return 1;
            }
            
            if (!cfg_loaded.model_path.empty()) {
                model_path = cfg_loaded.model_path;
            }
            has_config = true;
        }
        
        std::unique_ptr<llamaseed::Application> app;
        if (has_config) {
            app = std::make_unique<llamaseed::Application>(model_path, cfg_loaded);
        } else {
            const int n_ctx    = args.ctx_override     > 0 ? args.ctx_override     : 2048;
            const int n_threads = args.threads_override > 0 ? args.threads_override : 4;
            app = std::make_unique<llamaseed::Application>(model_path, n_ctx, n_threads);
        }
        
        llamaseed::Benchmark profiler(app->model(), app->context());
        
        // Set performance mode
        app->set_performance_mode(args.perf_mode);
        if (!args.cpu_affinity.empty()) {
            app->set_cpu_affinity(args.cpu_affinity);
        }
        
        // Run benchmark
        auto report = profiler.run(
            args.prompt.empty() ? "Halo, siapa kamu?" : args.prompt,
            64,  // max_tokens
            args.bench_mode  // Cold or Warm
        );
        
        report.model_path = model_path;
        std::cout << report.to_json() << "\n";
        
        return 0;
    } 
    catch (const std::exception& e) {
        std::cerr << "[Fatal Error] " << e.what() << "\n";
        return 1;
    }
}

} // namespace llamaseed::modes