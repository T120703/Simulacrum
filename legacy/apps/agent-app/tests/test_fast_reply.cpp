#include "agent/app/chat_agent.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <future>
#include <thread>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace simulacrum;

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) return 1;
    const auto config = fs::absolute(argv[1]);
    if (!fs::is_regular_file(engine::load_llm_config((config / "llm.json").string()).model.path)) {
        std::cout << "Model chat lokal tidak tersedia\n";
        return 77;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto dir = fs::temp_directory_path() / ("fast-reply-" + std::to_string(start.time_since_epoch().count()));
    fs::create_directory(dir);
    struct Cleanup {
        fs::path old, directory;
        ~Cleanup() { fs::current_path(old); fs::remove_all(directory); }
    } cleanup{fs::current_path(), dir};
    fs::current_path(dir);
    fs::create_directory_symlink(config, "config");

    agent::AgentConfig cfg;
    cfg.enable_startup_greeting = false;
    cfg.consolidation.enabled = false;
    cfg.cognitive.three_tier_enabled = false; // test ini menguji jalur chat/reasoning sinkron legacy
    cfg.debug.enabled = true;
    cfg.debug.log_full_prompt = false;
    cfg.budget.max_response_tokens = 48;
    std::promise<void> worker_started;
    agent::ChatAgent chat;
    std::string error;
    if (!chat.initialize(cfg, error)) throw std::runtime_error(error);
    ui::InferenceStats stats{};
    if (argc == 3 && std::string(argv[2]) == "work-context") {
        // Freeze the worker so its progress cannot change the reference assertions.
        chat.cognitive_core().stop();
        const auto& sid = cfg.chat_session_id;
        chat.add_goal_now("Laporan energi");
        auto& store = chat.cognitive_core().store();
        const auto first = store.referenced_work(sid);
        chat.add_goal_now("Laporan pasar");
        const auto second = store.referenced_work(sid);
        if (!first || !second || first == second) return 1;
        for (auto root : store.session_work_roots(sid)) {
            root.status = cognitive::GoalStatus::Blocked;
            if (!store.update_goal(root)) return 1;
        }
        chat.send_turn("Bagaimana status laporan energi?", stats, {});
        if (store.referenced_work(sid) != first) return 1;
        auto changed = chat.send_turn("Pakai contoh embun di bab kedua", stats, {});
        if (changed.find("Revisi tersimpan") == std::string::npos ||
            store.get_goal(first)->metadata.at("work_revisions").at(0).at("instruction") != "Pakai contoh embun di bab kedua") return 1;
        chat.send_turn("Tunda laporan itu dulu", stats, {});
        if (!store.get_goal(first)->metadata.value("work_paused", false) ||
            store.get_goal(second)->metadata.value("work_paused", false)) return 1;
        chat.send_turn("Ringkas kalimat ini: Air menguap karena panas.", stats, {});
        if (store.referenced_work(sid) != first) return 1;
        chat.shutdown();

        agent::ChatAgent reopened;
        if (!reopened.initialize(cfg, error)) throw std::runtime_error(error);
        reopened.cognitive_core().stop();
        auto reply = reopened.send_turn("Sudah sampai mana laporan tadi?", stats, {});
        auto& restored = reopened.cognitive_core().store();
        if (reply.empty() || restored.referenced_work(sid) != first || restored.list_goals(false).size() != 2) return 1;
        if (!restored.get_goal(first)->metadata.value("work_paused", false)) return 1;
        reopened.send_turn("Lanjutkan laporan itu", stats, {});
        if (restored.get_goal(first)->metadata.value("work_paused", true)) return 1;
        for (const auto& it : restored.list_intentions(false, sid))
            if (it.kind == cognitive::IntentionKind::ReplyUser && it.cue_text == "Sudah sampai mana laporan tadi?" &&
                it.linked_goal_id == first && it.status == cognitive::IntentionStatus::Fulfilled) return 0;
        return 1;
    }
    const bool active = argc == 3 && std::string(argv[2]) == "worker-active";
    int64_t existing_goal = 0;
    if (active) {
        chat.cognitive_core().stop();
        chat.cognitive_core().set_worker_decide_fn(
            [&, attempts = 0](const auto&, const auto&, const auto&, const auto& abort,
                              bool& cancelled, std::string&) mutable -> std::string {
                if (++attempts > 1) return "ACTION: COMPLETE\nTEXT: Pekerjaan dilanjutkan";
                worker_started.set_value();
                while (!abort->load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                cancelled = true;
                return {};
            });
        existing_goal = chat.cognitive_core().create_user_goal("Laporan energi");
        if (!existing_goal) return 1;
        chat.cognitive_core().start();
        if (worker_started.get_future().wait_for(std::chrono::seconds(10)) != std::future_status::ready) return 1;
    }
    ui::GenerationCallbacks callbacks;
    double first_ms = -1;
    const auto entered = std::chrono::steady_clock::now();
    callbacks.on_token = [&](const std::string& piece) {
        if (!piece.empty() && first_ms < 0)
            first_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - entered).count();
    };
    auto reply = chat.send_turn("Ringkas paragraf ini: Air menguap saat dipanaskan. Uap mendingin menjadi air.", stats, callbacks);
    auto trace = chat.recent_trace(100);
    auto intentions = chat.cognitive_core().store().list_intentions(false);
    size_t fulfilled = 0;
    for (const auto& intention : intentions)
        if (intention.kind == cognitive::IntentionKind::ReplyUser &&
            intention.status == cognitive::IntentionStatus::Fulfilled) ++fulfilled;
    auto generation = trace.find("request_reply route=fast");
    if (reply.empty() || first_ms < 0 || generation == std::string::npos ||
        trace.find("request_reply route=", generation + 1) != std::string::npos ||
        trace.find("request_goal_plan") != std::string::npos || fulfilled != 1 ||
        chat.cognitive_core().store().list_goals(false).size() != (active ? 1u : 0u)) {
        std::cerr << trace << '\n';
        return 1;
    }
    if (active) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (chat.cognitive_core().store().get_goal(existing_goal)->status != cognitive::GoalStatus::Achieved) {
            if (std::chrono::steady_clock::now() >= deadline) return 1;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        const auto steps = chat.cognitive_core().store().list_steps(existing_goal);
        if (steps.size() != 1 || steps.front().action_kind != "COMPLETE") return 1;
    }
    std::cout << "fast reply worker=" << (active ? "active resumed=yes" : "idle")
              << " chat=1 planner=0 goals_created=0 prompt_tokens=" << stats.prompt_tokens
              << " turn_ttft_ms=" << first_ms << '\n';
    first_ms = -1;
    const auto reasoning_started = std::chrono::steady_clock::now();
    callbacks.on_token = [&](const std::string& piece) {
        if (!piece.empty() && first_ms < 0)
            first_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - reasoning_started).count();
    };
    reply = chat.send_turn("Bandingkan dua usulan ini dan pilih satu: kereta lebih cepat, bus lebih murah.", stats, callbacks);
    const auto reasoning_trace = chat.recent_trace(100);
    const auto request = reasoning_trace.find("request_reply route=reasoning");
    if (reply.empty() || first_ms < 0 || request == std::string::npos ||
        reasoning_trace.find("request_reply route=", reasoning_trace.find("request_reply route=fast") + 1) != request ||
        reasoning_trace.find("request_reply route=", request + 1) != std::string::npos ||
        reasoning_trace.find("request_goal_plan") != std::string::npos ||
        chat.cognitive_core().store().list_goals(false).size() != (active ? 1u : 0u)) return 1;
    std::cout << "reasoning reply after fast turn chat=1 planner=0 goals_created=0 turn_ttft_ms=" << first_ms
              << " prompt_tokens=" << stats.prompt_tokens << '\n';
}
