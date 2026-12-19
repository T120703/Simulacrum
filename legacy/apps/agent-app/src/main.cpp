#include "agent/app/chat_agent.hpp"
#include "chat-interface/chat_cli.hpp"

#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <variant>

namespace {

void print_usage(const char* prog) {
    std::cout
        << "Usage: " << prog << " [options]\n\n"
        << "Options:\n"
        << "  --config <path>       Path ke agent.json (default: config/agent.json bila ada)\n"
        << "  --llm <path>          Override path llm.json\n"
        << "  --runtime <path>      Override path runtime.json\n"
        << "  --embedding <path>    Override path embedding.json\n"
        << "  --memory-dir <dir>    Override lokasi folder penyimpanan MemoryStore\n"
        << "  --session <id>        Override chat_session_id\n"
        << "  --max-tokens <N>      Maksimal token per jawaban\n"
        << "  --show-thinking       Tampilkan blok <think> di layar\n"
        << "  --debug               Aktifkan Debug & Trace Logger\n"
        << "  --debug-log <path>    Path file debug trace (default: logs/agent_debug.log)\n"
        << "  --prompt <teks>       Kirim 1 prompt otomatis lalu keluar\n"
        << "  --nexus-config <path> Aktifkan Nexus dengan config tersebut\n"
        << "  --headless-stdio      Jalankan NDJSON tanpa TUI/ncurses\n"
        << "  --no-greeting         Matikan sapaan pembuka otomatis saat startup\n"
        << "  -h, --help            Tampilkan bantuan ini\n";
}

int run_headless_stdio(simulacrum::agent::ChatAgent& agent) {
    auto transport = simulacrum::nexus::create_stdio_transport(
        {simulacrum::nexus::FramingMode::Ndjson});
    simulacrum::nexus::EndpointCapabilities caps;
    caps.endpoint_id = "stdio.headless";
    caps.display_name = "Headless stdio";
    caps.roles = {simulacrum::nexus::EndpointRole::UserIo};
    caps.event_subscriptions = {"chat/*", "outbox/*", "cognitive/context", "clock/update"};
    caps.clock.tick_interval_ms = 250;
    caps.clock.events = {simulacrum::nexus::ClockEventKind::Tick};
    const auto attached = agent.nexus_hub().attach_in_process(caps, transport);
    if (!attached.ok()) {
        std::cerr << "[agent-app] Gagal memasang stdio Nexus: " << attached.error_message << '\n';
        return 1;
    }

    std::mutex outbox_mutex;
    std::atomic<bool> running{true};
    const auto timer = agent.nexus_hub().scheduler().schedule_every(
        250, [&agent, &outbox_mutex, &running](const simulacrum::nexus::ClockEvent&) {
            std::lock_guard<std::mutex> lock(outbox_mutex);
            if (!running.load(std::memory_order_acquire)) return;
            for (const auto& item : agent.drain_outbox()) {
                simulacrum::nexus::IoEnvelope event;
                event.session_id = item.session_id;
                event.source_endpoint = "host.agent";
                event.kind = simulacrum::nexus::MessageKind::Notification;
                event.modality = simulacrum::nexus::Modality::Json;
                event.method = simulacrum::nexus::methods::kOutboxEmit;
                event.payload = simulacrum::nexus::Json{
                    {"outbox_id", item.outbox_id}, {"event_type", item.event_type},
                    {"linked_goal_id", item.linked_goal_id}, {"message", item.message},
                    {"payload", item.payload}, {"created_at_ms", item.created_at_ms}
                };
                (void)agent.nexus_hub().publish(std::move(event));
            }
        }, {"agent.outbox", agent.session_id(), true});
    if (timer == 0) {
        (void)agent.nexus_hub().detach_endpoint(caps.endpoint_id);
        std::cerr << "[agent-app] Gagal memasang timer outbox stdio\n";
        return 1;
    }

    while (transport->state() != simulacrum::nexus::TransportState::Closed &&
           transport->state() != simulacrum::nexus::TransportState::Failed)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    running.store(false, std::memory_order_release);
    (void)agent.nexus_hub().scheduler().cancel(timer);
    {
        std::lock_guard<std::mutex> barrier(outbox_mutex);
    }
    (void)agent.nexus_hub().detach_endpoint(caps.endpoint_id);
    transport->close();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string agent_cfg_path = "config/agent.json";
    simulacrum::agent::AgentConfig cfg;

    // Pre-scan --config agar file agent.json dimuat dulu sebelum override flag CLI lainnya
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--config") {
            agent_cfg_path = argv[i + 1];
            break;
        }
    }

    if (std::filesystem::is_regular_file(agent_cfg_path)) {
        try {
            cfg = simulacrum::agent::load_agent_config(agent_cfg_path);
        } catch (const std::exception& e) {
            std::cerr << "[agent-app] Gagal memuat " << agent_cfg_path << ": " << e.what() << "\n";
            return 1;
        }
    }

    std::string auto_prompt;
    bool headless_stdio = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto need_value = [&](const char* opt) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Error: opsi " << opt << " membutuhkan nilai.\n";
                std::exit(1);
            }
            return argv[++i];
        };

        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--config") {
            (void)need_value("--config");
        } else if (arg == "--llm") {
            cfg.llm_chat_config_path = need_value("--llm");
        } else if (arg == "--runtime") {
            cfg.runtime_config_path = need_value("--runtime");
        } else if (arg == "--embedding") {
            cfg.embedding_config_path = need_value("--embedding");
        } else if (arg == "--memory-dir") {
            cfg.memory_storage_dir_override = need_value("--memory-dir");
        } else if (arg == "--session") {
            cfg.chat_session_id = need_value("--session");
        } else if (arg == "--max-tokens") {
            cfg.budget.max_response_tokens = std::atoi(need_value("--max-tokens").c_str());
            if (cfg.budget.max_response_tokens <= 0) {
                std::cerr << "Error: --max-tokens harus > 0.\n";
                return 1;
            }
        } else if (arg == "--show-thinking") {
            cfg.strip_thinking = false;
        } else if (arg == "--debug") {
            cfg.debug.enabled = true;
        } else if (arg == "--debug-log") {
            cfg.debug.enabled  = true;
            cfg.debug.log_file = need_value("--debug-log");
        } else if (arg == "--prompt") {
            auto_prompt = need_value("--prompt");
        } else if (arg == "--nexus-config") {
            cfg.nexus.enabled = true;
            cfg.nexus.config_path = need_value("--nexus-config");
        } else if (arg == "--headless-stdio") {
            headless_stdio = true;
        } else if (arg == "--no-greeting") {
            cfg.enable_startup_greeting  = false;
            cfg.persona.startup_greeting = false;
        } else {
            std::cerr << "Error: argumen tidak dikenal: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    if (headless_stdio) std::cout.rdbuf(std::cerr.rdbuf());

    // Validasi & inisialisasi seluruh subsistem sebelum ncurses mengambil alih terminal
    simulacrum::agent::ChatAgent agent;
    std::string init_err;
    if (!agent.initialize(cfg, init_err)) {
        std::cerr << "[agent-app] Gagal inisialisasi: " << init_err << "\n";
        return 1;
    }

    if (headless_stdio) {
        const int status = run_headless_stdio(agent);
        agent.shutdown();
        return status;
    }

    {
        auto tui_pair = simulacrum::nexus::create_in_process_transport_pair({256, true});
        std::mutex tui_events_mutex;
        std::deque<simulacrum::nexus::IoEnvelope> tui_events;
        simulacrum::nexus::EndpointCapabilities tui_caps;
        tui_caps.endpoint_id = "tui.chat_cli";
        tui_caps.display_name = "ChatCLI";
        tui_caps.roles = {simulacrum::nexus::EndpointRole::UserIo};
        tui_caps.event_subscriptions = {"chat/*", "outbox/*", "cognitive/context", "clock/update"};
        tui_caps.clock.tick_interval_ms = std::max<int64_t>(1, cfg.nexus.tui_clock_interval_ms);
        tui_caps.clock.events = {simulacrum::nexus::ClockEventKind::Tick};
        tui_pair.endpoint_side->set_receive_handler([&tui_events_mutex, &tui_events](
                simulacrum::nexus::IoEnvelope&& event) {
            std::lock_guard<std::mutex> lock(tui_events_mutex);
            tui_events.push_back(std::move(event));
        });
        if (!tui_pair.endpoint_side->open().ok() ||
            !agent.nexus_hub().attach_in_process(tui_caps, tui_pair.host_side).ok()) {
            std::cerr << "[agent-app] Gagal memasang endpoint TUI ke Nexus\n";
            agent.shutdown();
            return 1;
        }

        simulacrum::ui::AppInfo info;
        info.title      = "LAM v2 Agent";
        info.model_info = agent.model_display_name() + " [" + agent.session_id() + "]" +
                          (agent.memory_enabled() ? " +MEM" : " (no-mem)");

        simulacrum::ui::ChatCLI* cli_ptr = nullptr;

        agent.set_memory_context_callback([&cli_ptr](const std::string& summary) {
            if (cli_ptr && !summary.empty()) {
                cli_ptr->add_pending_context("memory", summary);
            }
        });

        auto processor = [&agent](const std::string& input,
                                  simulacrum::ui::InferenceStats& stats,
                                  const simulacrum::ui::GenerationCallbacks& cb) {
            return agent.send_turn(input, stats, cb);
        };

        auto cmd_handler = [&agent, &cli_ptr](const std::string& cmd) -> bool {
            if (cmd == "/clear") {
                agent.reset();
                return false; // Biarkan ChatCLI juga membersihkan layar chat
            }
            if (cmd == "/info") {
                if (cli_ptr) cli_ptr->add_message("system", agent.info_summary());
                return true;
            }
            if (cmd == "/mem") {
                if (cli_ptr) cli_ptr->add_message("memory", agent.memory_summary());
                return true;
            }
            if (cmd == "/persona") {
                if (cli_ptr) cli_ptr->add_message("system", agent.persona_summary());
                return true;
            }
            if (cmd == "/persona reload") {
                if (cli_ptr) cli_ptr->add_message("system", agent.reload_persona());
                return true;
            }
            if (cmd == "/persona reset-emotion") {
                if (cli_ptr) cli_ptr->add_message("system", agent.reset_emotion());
                return true;
            }
            if (cmd == "/nexus") {
                if (cli_ptr) cli_ptr->add_message("system", agent.nexus_summary());
                return true;
            }
            if (cmd == "/nexus reload") {
                if (cli_ptr) cli_ptr->add_message("system", agent.reload_nexus_manifests());
                return true;
            }
            if (cmd == "/consolidate") {
                if (cli_ptr) {
                    cli_ptr->add_system_log("Menjalankan konsolidasi memori...");
                    cli_ptr->add_message("memory", agent.consolidate_now());
                    cli_ptr->add_system_log("");
                }
                return true;
            }
            if (cmd.rfind("/remember", 0) == 0) {
                std::string body = cmd.size() > 9 ? cmd.substr(9) : "";
                const size_t first = body.find_first_not_of(" \t");
                body = (first == std::string::npos) ? "" : body.substr(first);
                if (cli_ptr) cli_ptr->add_message("memory", agent.remember_now(body));
                return true;
            }
            if (cmd == "/debug") {
                const bool on = agent.toggle_debug();
                if (cli_ptr) {
                    cli_ptr->add_message("system",
                        std::string("Debug trace logger: ") + (on ? "AKTIF" : "NONAKTIF"));
                }
                return true;
            }
            if (cmd.rfind("/trace", 0) == 0) {
                size_t n = 12;
                if (cmd.size() > 6) {
                    const int parsed = std::atoi(cmd.substr(6).c_str());
                    if (parsed > 0) n = static_cast<size_t>(parsed);
                }
                if (cli_ptr) cli_ptr->add_message("system", agent.recent_trace(n));
                return true;
            }
            if (cmd == "/think") {
                const bool next_strip = !agent.strip_thinking();
                agent.set_strip_thinking(next_strip);
                if (cli_ptr) {
                    cli_ptr->set_strip_thinking(next_strip);
                    cli_ptr->add_message("system",
                        std::string("Tampilan <think>: ") + (next_strip ? "disembunyikan" : "ditampilkan"));
                }
                return true;
            }
            if (cmd == "/agents") {
                if (cli_ptr) cli_ptr->add_message("system", agent.agents_summary());
                return true;
            }
            if (cmd == "/goals") {
                if (cli_ptr) cli_ptr->add_message("system", agent.goals_summary());
                return true;
            }
            if (cmd == "/agenda") {
                if (cli_ptr) cli_ptr->add_message("system", agent.agenda_summary());
                return true;
            }
            if (cmd.rfind("/goal add ", 0) == 0) {
                if (cli_ptr) cli_ptr->add_message("system", agent.add_goal_now(cmd.substr(10)));
                return true;
            }
            if (cmd.rfind("/approve ", 0) == 0) {
                const int64_t gid = std::atoll(cmd.substr(9).c_str());
                if (cli_ptr) cli_ptr->add_message("system", agent.approve_goal_now(gid));
                return true;
            }
            if (cmd.rfind("/deny ", 0) == 0) {
                const int64_t gid = std::atoll(cmd.substr(6).c_str());
                if (cli_ptr) cli_ptr->add_message("system", agent.deny_goal_now(gid));
                return true;
            }
            if (cmd.rfind("/cancel ", 0) == 0) {
                const int64_t gid = std::atoll(cmd.substr(8).c_str());
                if (cli_ptr) cli_ptr->add_message("system", agent.cancel_goal_now(gid));
                return true;
            }
            if (cmd == "/outbox") {
                auto items = agent.drain_outbox();
                if (cli_ptr) {
                    if (items.empty()) {
                        cli_ptr->add_message("system", "Outbox kosong.");
                    } else {
                        for (const auto& it : items) {
                            cli_ptr->add_message(
                                it.event_type == "deferred_reply" ? "assistant" : "system",
                                it.message);
                        }
                    }
                }
                return true;
            }
            if (cmd == "/test-context") {
                if (cli_ptr) {
                    // Uji manual alur penggantian snapshot: B harus menggantikan A pada kedua panel.
                    cli_ptr->set_cognitive_context("tier2",
                        "[TEST SESSION A] tier2 system prompt old",
                        "tier2 old memory record",
                        "tier2 old input",
                        "tier2 old output");
                    cli_ptr->set_cognitive_context("tier3",
                        "[TEST SESSION A] tier3 system prompt old",
                        "tier3 old memory record",
                        "tier3 old input",
                        "tier3 old output");
                    cli_ptr->set_cognitive_context("tier2",
                        "[TEST SESSION B] Kamu adalah planner Tier 2. Pilih langkah berikutnya berdasarkan bukti.",
                        "[memory B] catatan memori Tier 2 terbaru",
                        "Bandingkan dua pendekatan dan simpulkan trade-off.",
                        "Tier 2 menyusun rencana baru dari konteks B.");
                    cli_ptr->set_cognitive_context("tier3",
                        "[TEST SESSION B] Kamu adalah worker Tier 3. Selesaikan satu tugas.",
                        "[memory B] catatan memori Tier 3 terbaru",
                        "Baca file src/main.cpp dan rangkum entry point.",
                        "Tier 3 menghasilkan ringkasan dari konteks B.");
                    cli_ptr->add_message("system", "Konteks uji disuntikkan. Panel menampilkan SESSION B; SESSION A harus sudah terhapus.");
                }
                return true;
            }
            if (cmd == "/help") {
                if (cli_ptr) {
                    cli_ptr->add_message("system",
                        "Perintah LAM v2:\n"
                        "  /info             Status model, sesi, & konteks\n"
                        "  /mem              Status MemoryStore, graf H-CSR, fokus topik, & antrean\n"
                        "  /persona          Status profil, emosi, trigger, & exemplar persona\n"
                        "  /persona reload   Muat ulang profil + backfill embedding + matcher\n"
                        "  /persona reset-emotion  Kembalikan emosi ke baseline\n"
                        "  /remember <teks>  Simpan langsung sebagai Fakta User [!INGAT]\n"
                        "  /consolidate      Jalankan konsolidasi 2-langkah sekarang\n"
                        "  /debug            Toggle debug trace logger (file + ring buffer)\n"
                        "  /trace [N]        Tampilkan N entri trace alur kerja terakhir\n"
                        "  /think            Toggle tampilan <think>\n"
                        "  /clear            Bersihkan Working Memory & KV cache (memori jangka panjang aman)\n"
                        "  /test-context     Suntikkan prompt contoh Tier 2/3 dan uji penggantian sesi\n"
                        "  /quit             Keluar\n"
                        "Scroll chat: ↑↓, PgUp/PgDn, Home/End | F1=chat, F2=Tier 2, F3=Tier 3 lalu scroll dengan tombol yang sama\n"
                        "Saat generate: Ctrl-C/ESC batal");
                }
                return true;
            }
            return false;
        };

        simulacrum::ui::ChatCLI cli(info, std::move(processor), std::move(cmd_handler));
        cli_ptr = &cli;
        cli.set_strip_thinking(cfg.strip_thinking);
        cli.set_context_size(agent.context_size());

        if (auto sw = cli.stats_widget(); sw && agent.cognitive_enabled()) {
            sw->set_streaming_slot(
                "cognitive",
                [&agent]() { return agent.cognitive_status_line(); },
                simulacrum::ui::color::SYSTEM,
                A_DIM,
                /*order=*/3);
        }

        cli.set_idle_tick_handler([&agent, &cli, &tui_events_mutex, &tui_events]() {
            std::deque<simulacrum::nexus::IoEnvelope> events;
            {
                std::lock_guard<std::mutex> lock(tui_events_mutex);
                events.swap(tui_events);
            }
            for (const auto& event : events) {
                if (event.method != simulacrum::nexus::methods::kChatDone) continue;
                const auto* payload = std::get_if<simulacrum::nexus::Json>(&event.payload);
                if (payload && payload->is_object()) {
                    const std::string text = payload->value("text", std::string{});
                    if (!text.empty()) cli.add_message("assistant", text);
                }
            }

            for (const auto& context : agent.drain_cognitive_contexts()) {
                cli.set_cognitive_context(context.tier, context.system_prompt, context.memory,
                                          context.input, context.output);
                simulacrum::nexus::IoEnvelope event;
                event.session_id = agent.session_id();
                event.source_endpoint = "host.agent";
                event.kind = simulacrum::nexus::MessageKind::Notification;
                event.modality = simulacrum::nexus::Modality::Json;
                event.method = simulacrum::nexus::methods::kCognitiveContext;
                event.payload = simulacrum::nexus::Json{
                    {"tier", context.tier}, {"system_prompt", context.system_prompt},
                    {"memory", context.memory}, {"input", context.input}, {"output", context.output}
                };
                (void)agent.nexus_hub().publish(std::move(event));
            }
            for (const auto& item : agent.drain_outbox()) {
                if (item.event_type == "deferred_reply" || item.event_type == "ask_user")
                    cli.add_message("assistant", item.message);
                else if (item.event_type == "approval_request")
                    cli.add_message("system", "[IZIN] " + item.message);
                else
                    cli.add_message("system", "[AGENDA] " + item.message);

                simulacrum::nexus::IoEnvelope event;
                event.session_id = item.session_id;
                event.source_endpoint = "host.agent";
                event.kind = simulacrum::nexus::MessageKind::Notification;
                event.modality = simulacrum::nexus::Modality::Json;
                event.method = simulacrum::nexus::methods::kOutboxEmit;
                event.payload = simulacrum::nexus::Json{
                    {"outbox_id", item.outbox_id}, {"event_type", item.event_type},
                    {"linked_goal_id", item.linked_goal_id}, {"message", item.message},
                    {"payload", item.payload}, {"created_at_ms", item.created_at_ms}
                };
                (void)agent.nexus_hub().publish(std::move(event));
            }
        }, 50);

        const bool show_greeting =
            auto_prompt.empty() && cfg.enable_startup_greeting && agent.persona_enabled();
        if (show_greeting) {
            cli.set_input_locked(true, "Memilih sapaan sesuai emosi...");
        }
        cli.run(auto_prompt, [&] {
            if (show_greeting) {
                const std::string greeting = agent.generate_startup_greeting();
                if (greeting.empty()) {
                    cli.add_message("system", "Sapaan pembuka tidak tersedia.");
                } else {
                    cli.add_message("assistant", greeting);
                }
            }
            cli.set_input_locked(true, "Menyiapkan cache percakapan...");
            agent.prepare_first_prompt();
            cli.set_input_locked(false);
        });
        (void)agent.nexus_hub().detach_endpoint("tui.chat_cli");
        tui_pair.endpoint_side->close();
    }

    agent.shutdown();
    return 0;
}