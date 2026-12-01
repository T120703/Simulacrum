// src/llama-seed/cli/modes/oneshot_mode.cpp
#include "llama-seed/cli/modes/oneshot_mode.hpp"
#include "llama-seed/core/application.hpp"
#include "llama-seed/core/config_loader.hpp"
#include <iostream>

namespace llamaseed::modes {

int run_oneshot(const CliArgs& args) {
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
        
        // Buat Application dengan config atau fallback ke legacy constructor
        std::unique_ptr<llamaseed::Application> app;
        if (has_config) {
            app = std::make_unique<llamaseed::Application>(model_path, cfg_loaded);
        } else {
            const int n_ctx    = args.ctx_override     > 0 ? args.ctx_override     : 2048;
            const int n_threads = args.threads_override > 0 ? args.threads_override : 4;
            app = std::make_unique<llamaseed::Application>(model_path, n_ctx, n_threads);
        }
        
        // Raw mode: tulis token langsung ke stdout
    std::streambuf* orig_buf = std::cout.rdbuf();
    auto on_token = [orig_buf](const std::string& piece) {
        std::ostream(orig_buf) << piece << std::flush;
    };
    
    // ✅ PERBAIKAN: Tampilkan log sistem (termasuk RAG) ke stderr
    // Menggunakan stderr agar output generasi (stdout) tetap bersih untuk piping/parse,
    // tapi tetap terlihat jelas di terminal dengan warna Cyan.
    auto on_log = [](const std::string& line) {
        std::cerr << "\033[1;36m[LOG]\033[0m " << line << "\n";
    };

    auto on_prompt_ready = [](size_t) {};
        
        app->process_user_input(
            args.prompt, 
            on_token, 
            on_prompt_ready, 
            on_log,
            /*strip_thinking=*/false
        );
        
        std::cout << "\n" << std::flush;
        return 0;
    } 
    catch (const std::exception& e) {
        std::cerr << "[Fatal Error] " << e.what() << "\n";
        return 1;
    }
}

} // namespace llamaseed::modes