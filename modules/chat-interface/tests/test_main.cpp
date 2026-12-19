#include "chat-interface/generation_controller.hpp"
#include "chat-interface/layout_node.hpp"
#include "chat-interface/layout_presets.hpp"
#include "chat-interface/stats_formatter.hpp"
#include "chat-interface/text_utils.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum::ui;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

void test_text_utils_utf8_and_ansi() {
    require(text::strip_ansi("\x1b[31mHalo\x1b[0m dunia") == "Halo dunia", "strip_ansi CSI");

    std::string s = "Aé🚀";
    require(text::utf8_display_width(s) == 4, "display width A(1)+é(1)+🚀(2)=4");
    require(text::utf8_truncate_to_width(s, 2) == "Aé", "truncate tidak membelah emoji");

    size_t pos = s.size();
    pos = text::utf8_prev_char_pos(s, pos);
    require(s.substr(pos) == "🚀", "prev_char_pos emoji");
    pos = text::utf8_prev_char_pos(s, pos);
    require(s.substr(pos, 2) == "é", "prev_char_pos latin multibyte");
    require(text::utf8_next_char_pos(s, 0) == 1, "next_char_pos ASCII");

    text::pop_last_utf8_char(s);
    require(s == "Aé", "pop_last_utf8_char");

    // "satu dua" (8 kolom) + newline + "tiga empat lima" -> 3 baris lagi
    auto lines = text::wrap_text("satu dua\ntiga empat lima", 8);
    require(lines.size() == 4, "wrap_text jaga newline dan batas kolom");
    require(lines[0] == "satu dua", "baris 0");
    require(lines[1] == "tiga", "baris 1");
    require(lines[2] == "empat", "baris 2: " + lines[2]);
    require(lines[3] == "lima",  "baris 3: " + lines[3]);
}

void test_layout_tree_and_classic_preset() {
    auto root = presets::classic_chat(3);
    root->layout({0, 0, 24, 80});

    auto* chat  = root->find("chat");
    auto* stats = root->find("stats");
    auto* input = root->find("input");
    require(chat && stats && input, "leaf classic_chat ditemukan");
    require(chat->rect().height == 20 && chat->rect().y == 0, "chat flex = 24 - 3 - 1");
    require(stats->rect().height == 3 && stats->rect().y == 20, "stats di bawah chat");
    require(input->rect().height == 1 && input->rect().y == 23, "input paling bawah");

    auto hbox = make_hbox();
    hbox->add_leaf("l", RegionSpec::ratio(0.25f));
    hbox->add_leaf("r", RegionSpec::flex(1.0f, 5));
    hbox->layout({0, 0, 10, 40});
    require(hbox->find("l")->rect().width == 10, "hbox ratio 25%");
    require(hbox->find("r")->rect().width == 30, "hbox flex sisa");

    auto cognitive = presets::cognitive_chat();
    cognitive->layout({0, 0, 24, 100});
    const auto* tier1 = cognitive->find("chat");
    const auto* tier2 = cognitive->find("tier2");
    const auto* tier3 = cognitive->find("tier3");
    const auto* input_cognitive = cognitive->find("input");
    require(tier1 && tier2 && tier3 && input_cognitive, "tiga panel kognitif dan input ditemukan");
    require(tier1->rect().x == 0 && tier1->rect().width == 50, "Tier 1 memakai 50% lebar area chat");
    require(tier2->rect().x == 50 && tier2->rect().y == 0 && tier2->rect().width == 50 && tier2->rect().height == 10,
            "Tier 2 occupies upper half of right panel");
    require(tier3->rect().x == 50 && tier3->rect().y == 10 && tier3->rect().width == 50 && tier3->rect().height == 10,
            "Tier 3 occupies lower half of right panel");
    require(input->rect().y == 23 && input->rect().height == 1, "input tetap di bagian bawah");
}

void test_stats_formatter_alignment() {
    InferenceStats st;
    st.prompt_tokens = 128;
    st.decode_tps    = 45.6;
    st.gen_tokens    = 64;
    st.gen_tps       = 18.2;
    st.cache_hit     = true;
    st.reused_tokens = 32;
    st.reuse_tps     = 120.5;
    st.total_time_ms = 3456.78;
    st.context_usage_percent = 42.0;

    std::string footer = StatsFormatter::format_footer(st);
    std::istringstream iss(footer);
    std::string line;
    int expected_w = -1;
    while (std::getline(iss, line)) {
        int w = text::utf8_display_width(line);
        if (expected_w < 0) expected_w = w;
        require(w == expected_w, "semua baris box footer harus sejajar: " + line);
    }

    auto status = StatsFormatter::format_status_line(st);
    require(status.find("ctx: 42%") != std::string::npos, "status line ctx");
}

void test_generation_controller_stream_and_cancel() {
    // 1. Streaming token + reasoning + log
    {
        ChatState state;
        GenerationController ctrl(state, [](const std::string& in, InferenceStats& st,
                                            const GenerationCallbacks& cb) {
            cb.on_prompt_ready(12);
            cb.on_log("loading...");
            cb.on_reasoning("berpikir");
            cb.on_token("Halo ");
            cb.on_token(in);
            st.gen_tokens = 2;
            return "Halo " + in;
        });

        ctrl.start("LAM");
        while (!state.generation_done.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ctrl.finish();

        require(state.pending_response == "Halo LAM", "response cocok");
        require(state.pending_reasoning == "berpikir", "reasoning terekam");
        require(state.streaming_prompt_tokens.load() == 12, "prompt tokens");
        require(state.has_stats && state.last_stats.gen_tokens == 2, "stats disimpan");
    }

    // 2. Pembatalan via cancel() menyalakan abort_signal
    {
        ChatState state;
        std::atomic<bool> saw_abort{false};
        GenerationController ctrl(state, [&](const std::string&, InferenceStats&,
                                             const GenerationCallbacks& cb) {
            for (int i = 0; i < 200; ++i) {
                if (cb.abort_signal && cb.abort_signal->load()) {
                    saw_abort.store(true);
                    return std::string("terhenti");
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return std::string("selesai");
        });

        ctrl.start("uji");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        ctrl.cancel();
        while (!state.generation_done.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ctrl.finish();
        require(saw_abort.load(), "cancel() harus memicu abort_signal di worker");
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"text_utils UTF-8 & ANSI",           test_text_utils_utf8_and_ansi},
        {"layout tree & classic_chat preset", test_layout_tree_and_classic_preset},
        {"stats_formatter alignment",         test_stats_formatter_alignment},
        {"generation_controller stream/cancel", test_generation_controller_stream_and_cancel},
    };

    int failed = 0;
    std::cout << "=== CHAT-INTERFACE UNIT TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try {
            fn();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
