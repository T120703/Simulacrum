#include "cognitive/cognitive_core.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::cognitive;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("cognitive-s2-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_tool_registry_sandbox_and_parser() {
    TempDir tmp;
    {
        std::ofstream f(tmp.path / "notes.txt");
        f << "baris satu\nERROR: link sqlite gagal\nbaris tiga\n";
    }

    ToolRegistry reg;
    reg.register_builtin_workspace_tools();
    ToolPolicy pol;

    // 1. Path traversal harus ditolak sandbox!
    auto bad = reg.execute("fs_read", "../../etc/passwd | 1 | 5", tmp.path.string(), pol);
    require(!bad.ok, "path traversal di luar workspace_root wajib ditolak");

    // 2. fs_list, fs_read, fs_grep berjalan di dalam workspace
    auto ls = reg.execute("fs_list", "", tmp.path.string(), pol);
    require(ls.ok && ls.output.find("notes.txt") != std::string::npos, "fs_list menemukan notes.txt");

    auto rd = reg.execute("fs_read", "notes.txt | 2 | 1", tmp.path.string(), pol);
    require(rd.ok && rd.output.find("ERROR: link sqlite gagal") != std::string::npos, "fs_read baris 2");

    auto gr = reg.execute("fs_grep", "sqlite", tmp.path.string(), pol);
    require(gr.ok && gr.output.find("notes.txt:2:") != std::string::npos, "fs_grep menemukan baris 2");

    // 3. Tier 1 (fs_write) butuh approval by default
    require(!reg.requires_approval("fs_read", pol), "Tier 0 tidak butuh approval");
    require(reg.requires_approval("fs_write", pol), "Tier 1 butuh approval saat allow_workspace_write_auto=false");

    // 4. Parser Format-A & GBNF grammar
    require(!WorkerActionParser::gbnf_grammar().empty(), "gbnf_grammar non-empty");
    auto a_tool = WorkerActionParser::parse("ACTION: TOOL\nTOOL: fs_read\nARGS: notes.txt | 1 | 5\n");
    require(a_tool.kind == WorkerActionKind::Tool && a_tool.tool_name == "fs_read", "parse TOOL");

    auto a_dec = WorkerActionParser::parse("ACTION: DECOMPOSE\nSUBGOALS:\n- Cek CMake\n- Cek SQLite\n");
    require(a_dec.kind == WorkerActionKind::Decompose && a_dec.subgoals.size() == 2, "parse DECOMPOSE");
}

void test_cognitive_core_defer_branch_approval_and_timeout() {
    TempDir tmp;
    {
        std::ofstream f(tmp.path / "build.log");
        f << "line 1 ok\nerror: undefined reference to sqlite3_open\n";
    }

    CognitiveCore core;
    CognitiveCoreConfig cfg;
    cfg.db_path                = (tmp.path / "cognitive.sqlite").string();
    cfg.default_workspace_root = tmp.path.string();
    cfg.tool_policy.allow_workspace_write_auto = false;

    std::string err;
    require(core.open(cfg, err), "open CognitiveCore: " + err);

    core.set_traits_provider([]() {
        CognitiveTraits t;
        t.priority_discipline        = 0.70f;
        t.quick_win_bias             = 0.50f;
        t.social_responsiveness      = 0.45f;
        t.default_reply_max_defer_ms = 10000;
        t.allow_deferred_reply       = true;
        return t;
    });

    int call_no = 0;
    core.set_worker_decide_fn([&](const std::string&, const std::string&, const std::string&,
                                  const std::shared_ptr<std::atomic<bool>>&,
                                  bool& cancelled, std::string&) -> std::string {
        cancelled = false;
        ++call_no;
        if (call_no == 1) return "ACTION: TOOL\nTOOL: fs_read\nARGS: build.log | 1 | 10\n";
        if (call_no == 2) return "ACTION: DECOMPOSE\nSUBGOALS:\n- Cek CMakeLists\n- Patch link sqlite\n";
        if (call_no == 3) return "ACTION: TOOL\nTOOL: fs_write\nARGS: fix.txt | patch ok\n";
        return "ACTION: COMPLETE\nTEXT: Semua beres.\n";
    });

    bool deferred_reply_sent = false;
    core.set_deferred_reply_fn([&](const AgendaIntention&, const std::string& progress,
                                   const std::shared_ptr<std::atomic<bool>>&,
                                   bool& cancelled) -> std::string {
        cancelled = false;
        deferred_reply_sent = true;
        return "Progres sementara: " + progress;
    });

    // 1. User kirim tugas -> DeferReply (batas waktu 10 detik dari t=1000 -> deadline t=11000)
    IncomingMessageInput msg;
    msg.user_text          = "Cek build.log lalu perbaiki error-nya";
    msg.now_ms             = 1000;
    msg.urgency            = 0.55f;
    msg.social_expectation = 0.60f;
    msg.spawns_goal        = true;
    msg.goal_title         = "Perbaiki error build.log";
    msg.goal_importance    = 0.90f;

    auto sub = core.submit_user_message(msg);
    require(sub.decision.kind == ReplyDecisionKind::DeferReply && sub.created_goal_id > 0,
            "pesan kerja harus menghasilkan DeferReply & GoalTask baru");

    IncomingMessageInput quick;
    quick.user_text = "Ringkas paragraf ini";
    quick.now_ms = 1100;
    quick.foreground_reply = true;
    auto direct = core.submit_user_message(quick);
    require(direct.decision.kind == ReplyDecisionKind::ReplyNow && direct.created_goal_id == 0 &&
            direct.reply_intention_id > 0, "foreground reply proceeds with a competing goal");
    require(core.mark_intention_fulfilled(direct.reply_intention_id), "complete foreground reply");

    // 2. Step 1 (t=1500): jalankan fs_read
    auto st1 = core.step_once(1500);
    require(st1.executed && st1.goal_id == sub.created_goal_id, "step 1 jalankan fs_read");

    // 3. Step 2 (t=2000): DECOMPOSE -> induk otomatis naik menjadi Hard (2 cabang) & lahir 2 sub-goal!
    auto st2 = core.step_once(2000);
    require(st2.executed, "step 2 jalankan DECOMPOSE");
    auto parent_after = core.store().get_goal(sub.created_goal_id);
    require(parent_after.has_value() &&
            parent_after->status == GoalStatus::WaitingChildren &&
            parent_after->branch_count == 2 &&
            parent_after->difficulty == DifficultyClass::Hard,
            "DECOMPOSE harus menaikkan induk menjadi Hard dengan 2 cabang");

    auto children = core.store().list_goals(true, sub.created_goal_id);
    require(children.size() == 2, "harus lahir 2 sub-goal anak");

    children.front().depends_on = {children.back().goal_id};
    require(core.store().update_goal(children.front()), "persist dependency");

    // 4. Step 3 (t=2500): anak memanggil fs_write (Tier 1) -> masuk WaitingApproval!
    auto st3 = core.step_once(2500);
    require(st3.goal_id == children.back().goal_id && st3.executed && st3.summary.find("waiting_approval") != std::string::npos,
            "fs_write harus menunggu approval");
    const auto snap_wait = core.snapshot(2500);
    require(snap_wait.pending_approvals_count == 1 && snap_wait.reply_deferred,
            "snapshot merekam approval & sisa waktu tunda balasan");
    const std::string bar = CognitiveCore::format_status_line(snap_wait);
    require(bar.find("balas dlm") != std::string::npos, "status bar StatsWidget menampilkan sisa waktu balas");

    // Approve goal anak -> file fix.txt benar-benar tertulis
    std::string app_msg;
    require(core.approve_goal(st3.goal_id, app_msg), "approve_goal gagal: " + app_msg);
    require(std::filesystem::is_regular_file(tmp.path / "fix.txt"), "fix.txt harus tercipta pasca approve");

    // 5. Batas waktu tunda habis (t=11500 >= 11000) -> DeferredReplyFn wajib dieksekusi & masuk outbox!
    auto st4 = core.step_once(11500);
    require(st4.executed && st4.forced_by_timeout && deferred_reply_sent,
            "saat batas waktu habis, balasan tertunda wajib segera dikirim");

    auto outbox = core.store().pop_undelivered_outbox("default", 10);
    bool found_reply = false;
    for (const auto& o : outbox) {
        if (o.event_type == "deferred_reply") found_reply = true;
    }
    require(core.step_once(12000).goal_id == children.back().goal_id, "prerequisite completes first");
    require(core.step_once(13000).goal_id == children.front().goal_id, "dependent runs next");
    require(core.store().get_goal(sub.created_goal_id)->status == GoalStatus::InProgress, "parent resumed");
    auto steps = core.store().list_steps(sub.created_goal_id);
    bool joined = false;
    for (const auto& step : steps) {
        if (step.action_kind == "JOIN")
            joined = step.observation_summary.find(children.front().title) != std::string::npos &&
                     step.observation_summary.find(children.back().title) != std::string::npos;
    }
    require(joined, "join collects both child outcomes");
    require(found_reply, "deferred_reply harus muncul di proactive_outbox");
}

void test_anti_loop_guard() {
    TempDir tmp;
    CognitiveCore core;
    CognitiveCoreConfig cfg;
    cfg.db_path                = (tmp.path / "loop.sqlite").string();
    cfg.default_workspace_root = tmp.path.string();
    std::string err;
    require(core.open(cfg, err), "open loop store");

    // Mock LLM selalu mengulang tool & argumen identik
    core.set_worker_decide_fn([](const std::string&, const std::string&, const std::string&,
                                 const std::shared_ptr<std::atomic<bool>>&,
                                 bool& cancelled, std::string&) -> std::string {
        cancelled = false;
        return "ACTION: TOOL\nTOOL: fs_list\nARGS: .\n";
    });

    const int64_t gid = core.create_user_goal("Cek folder berulang");
    require(core.step_once(1000).executed, "step 1");
    require(core.step_once(2000).executed, "step 2");
    auto s3 = core.step_once(3000);
    require(s3.executed && s3.summary.find("anti_loop_guard") != std::string::npos,
            "pengulangan ke-3 identik wajib dihentikan oleh anti_loop_guard");
    require(core.store().get_goal(gid)->status == GoalStatus::Blocked, "goal ditandai Blocked");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"ToolRegistry sandbox, built-in tools, & WorkerActionParser",
         test_tool_registry_sandbox_and_parser},
        {"CognitiveCore DeferReply, DECOMPOSE->Hard, Approval, & Timeout Escalation",
         test_cognitive_core_defer_branch_approval_and_timeout},
        {"CognitiveCore anti-loop guard memutus pengulangan tool identik",
         test_anti_loop_guard},
    };

    int failed = 0;
    std::cout << "=== COGNITIVE CORE STAGE 2 TESTS ===\n";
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
