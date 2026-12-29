#include "ui_bridge.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>

using namespace simulacrum;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {
void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error("agent-chat-ui gagal: " + reason);
}

struct Temp {
    fs::path dir = fs::temp_directory_path() / ("sim-chat-ui-" + std::to_string(getpid()) + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { check(fs::create_directory(dir), "buat direktori sementara"); }
    ~Temp() { std::error_code ec; fs::remove_all(dir, ec); }
};

std::string joined(const std::shared_ptr<ui::ChatWidget>& widget) {
    std::string out;
    for (const auto& m : widget->messages()) out += "[" + m.role + "] " + m.content + "\n";
    return out;
}
} // namespace

int main() try {
    Temp tmp;
    agent::Conversation conversation(tmp.dir.string());
    std::atomic<int> think_calls{0};
    agent::ThinkingLoop thinking(conversation, 4096, [&](const machina::GenerateRequest&) -> std::string {
        const int n = ++think_calls;
        return n == 1 ? "RINGKASAN_PRIVAT_1" : "KESIMPULAN_PRIVAT_2";
    }, {{}, {}, [] { return int64_t{0}; }});

    std::string event;
    bool finished = false;
    bool saw_log = false;
    bool delivery_ok = false;

    std::unique_ptr<agent::CognitiveUIBridge> bridge;
    ui::ChatCLI cli({"Simulacrum", "test-model"},
        [&](const std::string& input, ui::InferenceStats& stats,
            const ui::GenerationCallbacks& cb) -> std::string {
            agent::ThinkingLoop::SpeakerSlot slot(thinking);
            finished = false;
            if (cb.on_log) { cb.on_log("Menganalisis giliran..."); saw_log = true; }
            auto turn = conversation.begin(input, 4096);
            event = turn.event;
            auto reply = thinking.respond(turn, [&](const machina::GenerateRequest&) {
                stats.prompt_tokens = 42;
                stats.gen_tokens = 8;
                return R"({"type":"public","text":"Baik, catatan sudah disimpan."})";
            }, cb.abort_signal, cb.on_log);
            finished = !reply.empty();
            if (finished && cb.on_token) cb.on_token(reply);
            return reply;
        });

    bridge = std::make_unique<agent::CognitiveUIBridge>(cli, conversation, thinking);
    bridge->attach(50);

    std::string tier2_after_turn, tier3_after_turn, chat_after_turn;
    cli.set_delivery_handler([&](const std::string& text, bool complete) {
        conversation.acknowledge(event, text, complete && finished);
        bridge->sync(true);
        delivery_ok = complete && text == "Baik, catatan sudah disimpan.";
        chat_after_turn = joined(cli.chat_widget());
        tier2_after_turn = joined(cli.tier2_widget());
        tier3_after_turn = joined(cli.tier3_widget());
    });
    cli.set_context_size(8192);

    bool initial_synced = false;
    cli.run("Catat: [anggrek] Bagaimana menyiram anggrek?", [&] {
        bridge->sync(true);
        const auto t2 = joined(cli.tier2_widget());
        const auto t3 = joined(cli.tier3_widget());
        initial_synced = t2.find("Menunggu aktivitas Tier 2") == std::string::npos &&
                         t2.find("[thinking]") != std::string::npos &&
                         t3.find("Menunggu aktivitas Tier 3") == std::string::npos &&
                         t3.find("[drives]") != std::string::npos &&
                         cli.stats_widget()->has_slot("cognitive");
    });

    check(initial_synced, "sinkronisasi awal Tier 2/Tier 3/HUD gagal");
    check(cli.tier2_widget()->panel_title() == "Thinking & Consilium" &&
          cli.tier3_widget()->panel_title() == "Behavior & Drives",
          "judul panel kanan tidak sesuai");
    check(saw_log && delivery_ok, "log atau delivery handler gagal");
    check(chat_after_turn.find("Baik, catatan sudah disimpan.") != std::string::npos &&
          chat_after_turn.find("{\"type\"") == std::string::npos,
          "konten chat publik tidak bersih: " + chat_after_turn);
    check(tier2_after_turn.find("route=direct") != std::string::npos &&
          tier2_after_turn.find("phase=Closing") != std::string::npos,
          "Tier 2 tidak menampilkan routing/phase: " + tier2_after_turn);
    check(tier3_after_turn.find("1/256") != std::string::npos &&
          tier3_after_turn.find("topic/") != std::string::npos &&
          tier3_after_turn.find("episodes=1 facts=1") != std::string::npos,
          "Tier 3 tidak menampilkan objek & Memoria: " + tier3_after_turn);
    check(tier3_after_turn.find("anggrek") == std::string::npos &&
          tier3_after_turn.find("menyiram") == std::string::npos,
          "isi catatan Memoria bocor ke Tier 3: " + tier3_after_turn);

    // Uji sinkronisasi aktivitas Thinking terjadwal tanpa membocorkan isi checkpoint.
    const auto id = thinking.schedule("proyek anggrek");
    for (int i = 0; i < 500 && thinking.status().find("completed 2/2") == std::string::npos; ++i)
        std::this_thread::sleep_for(5ms);
    check(thinking.status().find("completed 2/2") != std::string::npos, "Thinking terjadwal tidak selesai");
    bridge->sync(true);

    const auto t2_final = joined(cli.tier2_widget());
    check(t2_final.find("done=1") != std::string::npos &&
          t2_final.find("#" + std::to_string(id) + " completed 2/2") != std::string::npos,
          "Tier 2 tidak menampilkan progres agenda selesai: " + t2_final);
    check(t2_final.find("RINGKASAN_PRIVAT_1") == std::string::npos &&
          t2_final.find("KESIMPULAN_PRIVAT_2") == std::string::npos,
          "isi checkpoint privat bocor ke Tier 2: " + t2_final);

    const auto report = agent::format_status_report(conversation.cognitive_snapshot(), thinking.snapshot());
    check(report.find("Thinking:") != std::string::npos &&
          report.find("Drives:") != std::string::npos &&
          report.find("Objects: 1/256") != std::string::npos,
          "format /status tidak lengkap: " + report);

    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
