// src/llama-seed/cli/modes/chat_mode.cpp
#include "llama-seed/cli/modes/chat_mode.hpp"
#include "llama-seed/cli/modes/arg_parser.hpp"
#include "llama-seed/cli/modes/startup_banner.hpp"
#include "llama-seed/core/config_loader.hpp"
#include "llama-seed/core/application.hpp"
#include "chat-interface/chat_cli.hpp"
#include "chat-interface/notification_widget.hpp"  // ← BARU
#include <iostream>
#include <sstream>
#include <memory>

namespace llamaseed::modes {

// =============================================================================
// NOTIFICATION POLICY HELPER (Root Project Logic)
// =============================================================================
// Mengatur business logic: kapan notifikasi harus di-dismiss
// berdasarkan state aplikasi. TIDAK ada di chat-interface module.
// =============================================================================
class NotificationPolicy {
public:
    explicit NotificationPolicy(std::shared_ptr<ui::NotificationWidget> widget)
        : widget_(std::move(widget)) {}

    // Policy: Generation notification
    // - Tambah saat generasi mulai
    // - Dismiss saat generasi selesai
    void on_generation_start() {
        if (widget_) {
            widget_->info(" Generating response...", 0);  // 0 = permanent
            generating_notif_index_ = static_cast<int>(widget_->active_count()) - 1;
        }
    }

    void on_generation_done() {
        if (widget_ && generating_notif_index_ >= 0) {
            widget_->dismiss(static_cast<size_t>(generating_notif_index_));
            generating_notif_index_ = -1;
            widget_->success("✅ Generation complete", 3000);  // 3 detik
        }
    }

    // Policy: Context guard logs
    // - Tambah saat ada log dari context guard
    // - Biarkan timer yang handle dismissal (8 detik)
    void on_context_guard_log(const std::string& message, bool is_warning) {
        if (widget_) {
            if (is_warning) {
                widget_->warning(message, 8000);  // 8 detik
            } else {
                widget_->info(message, 8000);
            }
        }
    }

    // Policy: Error notification
    // - Tambah saat ada error
    // - Manual dismiss (duration = 0)
    void on_error(const std::string& message) {
        if (widget_) {
            widget_->error(message, 0);  // 0 = permanent
        }
    }

    // Policy: Cache loading
    // - Tambah saat loading cache
    // - Dismiss saat streaming mulai
    void on_cache_loading() {
        if (widget_) {
            widget_->info("📦 Loading prompt cache...", 0);  // permanent
            cache_notif_index_ = static_cast<int>(widget_->active_count()) - 1;
        }
    }

    void on_streaming_start() {
        if (widget_ && cache_notif_index_ >= 0) {
            widget_->dismiss(static_cast<size_t>(cache_notif_index_));
            cache_notif_index_ = -1;
        }
    }

    // Clear semua
    void clear_all() {
        if (widget_) {
            widget_->dismiss_all();
        }
    }

private:
    std::shared_ptr<ui::NotificationWidget> widget_;
    int generating_notif_index_ = -1;
    int cache_notif_index_ = -1;
};

// =============================================================================
// RUN CHAT
// =============================================================================
int run_chat(const CliArgs& args) {
    try {
        AutoConfig auto_cfg = get_auto_config(args.perf_mode);
        int n_ctx     = args.ctx_override     > 0 ? args.ctx_override     : auto_cfg.n_ctx;
        int n_threads = args.threads_override > 0 ? args.threads_override : auto_cfg.n_threads;

        std::string model_path = args.model_path;
        llamaseed::ApplicationConfig cfg_loaded;
        bool has_config = false;

        if (!args.config_path.empty()) {
            cfg_loaded = llamaseed::load_config_from_json(
                args.config_path,
                args.ctx_override,
                args.threads_override
            );
            std::string validation_error;
            if (!cfg_loaded.validate(validation_error)) {
                std::cerr << "[Fatal] Config validation failed: " << validation_error << "\n";
                return 1;
            }
            n_ctx = cfg_loaded.context.n_ctx;
            n_threads = cfg_loaded.context.n_threads;
            if (!cfg_loaded.model_path.empty()) {
                model_path = cfg_loaded.model_path;
            }
            has_config = true;
        }

        std::unique_ptr<llamaseed::Application> app;
        if (has_config) {
            app = std::make_unique<llamaseed::Application>(model_path, cfg_loaded);
        } else {
            app = std::make_unique<llamaseed::Application>(model_path, n_ctx, n_threads);
        }

        // Apply performance mode
        if (has_config) {
            llamaseed::PerformanceMode pm = llamaseed::PerformanceMode::Hybrid;
            if (cfg_loaded.perf_mode == "performance") pm = llamaseed::PerformanceMode::Performance;
            else if (cfg_loaded.perf_mode == "battery") pm = llamaseed::PerformanceMode::BatterySaver;
            else if (cfg_loaded.perf_mode == "balanced") pm = llamaseed::PerformanceMode::Balanced;
            app->set_performance_mode(pm);
        } else {
            app->set_performance_mode(args.perf_mode);
            if (!args.cpu_affinity.empty()) {
                app->set_cpu_affinity(args.cpu_affinity);
            }
        }

        // Print banner
        CliArgs args_with_resolved = args;
        args_with_resolved.ctx_override     = n_ctx;
        args_with_resolved.threads_override = n_threads;
        print_startup_banner(args_with_resolved, app->cpu_topology(), "Interactive Chat");

        const bool strip_thinking = !args.raw_mode;

        llamaseed::ui::AppInfo info;
        info.title = args.raw_mode
            ? "LlamaSeed v0.5 (Raw | " + std::string(llamaseed::performance_mode_name(args.perf_mode)) + ")"
            : "LlamaSeed v0.5 (" + std::string(llamaseed::performance_mode_name(args.perf_mode)) + ")";
        info.model_info = app->get_model_info();

        // =====================================================================
        // NOTIFICATION WIDGET SETUP (BARU)
        // =====================================================================
        auto notif_widget = std::make_shared<ui::NotificationWidget>("log", 3, 5000);
        NotificationPolicy policy(notif_widget);

        // Wire processor dengan policy
        llamaseed::ui::ChatCLI* cli_ptr = nullptr;

        auto processor = [&app, &policy, strip_thinking, &cli_ptr](
                const std::string& input,
                llamaseed::InferenceStats& stats,
                const std::function<void(const std::string&)>& on_token,
                const std::function<void(size_t)>& on_prompt_ready,
                const std::function<void(const std::string&)>& on_log) -> std::string {

            // Policy: Generation start
            policy.on_generation_start();

            auto response = app->process_user_input(
                input, on_token, on_prompt_ready, on_log, strip_thinking);

            stats = response.stats;
            
            // Policy: Generation done
            policy.on_generation_done();

            return response.content;
        };

        auto cmd_handler = [&app](const std::string& cmd) -> bool {
            if (cmd == "/clear") {
                app->clear_conversation();
                return true;
            }
            if (cmd == "/perf" || cmd == "/performance") {
                app->set_performance_mode(llamaseed::PerformanceMode::Performance);
                return true;
            }
            if (cmd == "/battery") {
                app->set_performance_mode(llamaseed::PerformanceMode::BatterySaver);
                return true;
            }
            if (cmd == "/balanced") {
                app->set_performance_mode(llamaseed::PerformanceMode::Balanced);
                return true;
            }
            if (cmd == "/hybrid") {
                app->set_performance_mode(llamaseed::PerformanceMode::Hybrid);
                return true;
            }
            if (cmd == "/status") {
                std::ostringstream oss;
                oss << "Performance mode: "
                    << llamaseed::performance_mode_name(app->get_performance_mode()) << "\n";
                oss << "  hybrid      → Big cores (prefill) → Little cores (gen)\n";
                oss << "  performance → Big cores only\n";
                oss << "  battery     → Little cores only\n";
                oss << "  balanced    → All cores";
                std::cout << "\n" << oss.str() << "\n";
                return true;
            }
            if (cmd == "/help") {
                std::cout << "\n"
                    "Perintah:\n"
                    "  /perf        - Mode performa (big cores only)\n"
                    "  /battery     - Mode hemat baterai (little cores only)\n"
                    "  /balanced    - Mode seimbang (all cores)\n"
                    "  /hybrid      - Mode hybrid (big→prefill, little→gen) [DEFAULT]\n"
                    "  /status      - Tampilkan mode aktif\n"
                    "  /quit        - Keluar aplikasi\n"
                    "\n"
                    "Scroll: ↑↓ (1 baris), PgUp/PgDn (1 halaman), Home/End\n";
                return true;
            }
            if (cmd == "/quit" || cmd == "/exit") {
                return false;
            }
            std::cerr << "[Chat] Perintah tidak dikenal: " << cmd << "\n";
            std::cerr << "[Chat] Ketik /help untuk daftar perintah\n";
            return true;
        };

        llamaseed::ui::ChatCLI cli(info, processor, cmd_handler);

        cli_ptr = &cli;

        // =====================================================================
        // WIRE NOTIFICATION WIDGET KE CHATCLI (BARU)
        // =====================================================================
        cli.set_notification_widget(notif_widget);

        cli.set_strip_thinking(strip_thinking);
        cli.set_context_size(n_ctx);

        if (args.raw_mode) {
            cli.add_message("system", "System: " + app->get_system_prompt());
        }

        {
            std::ostringstream welcome;
            welcome << "Mode: " << llamaseed::performance_mode_name(args.perf_mode)
                    << " | Topology: " << app->cpu_topology().topology_signature() << "\n";
            welcome << "Ketik /help untuk daftar perintah, /status untuk info mode.";
            cli.add_message("system", welcome.str());
        }

        cli.run();
        return 0;
    }
    catch (const std::exception& e) {
        std::cerr << "[Fatal Error] " << e.what() << "\n";
        return 1;
    }
}

} // namespace llamaseed::modes