#include "thinking.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace agent = simulacrum::agent;
namespace machina = simulacrum::machina;
using Json = nlohmann::json;

void check(bool ok, const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}

template <class Pred>
bool wait_for(Pred&& pred, int timeout_ms = 8000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

struct EnvGuard {
    std::string key;
    bool had = false;
    std::string prev;
    EnvGuard(std::string k, const std::string& val) : key(std::move(k)) {
        if (const char* p = std::getenv(key.c_str())) { had = true; prev = p; }
        setenv(key.c_str(), val.c_str(), 1);
    }
    ~EnvGuard() {
        if (had) setenv(key.c_str(), prev.c_str(), 1);
        else unsetenv(key.c_str());
    }
};
} // namespace

int main() {
    EnvGuard env_mem("SIMULACRUM_MEMORY_CONFIG", "");
    const auto dir = std::filesystem::temp_directory_path() / "simulacrum-agent-multitask-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // 1. Round-robin interleaving for equal-urgency tasks (A & B alternate 1 step each)
    {
        agent::Conversation conv((dir / "rr").string());
        conv.set_context_length(4096);
        std::mutex trace_mu;
        std::vector<std::string> trace;

        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto payload = Json::parse(chat.messages.back().content);
            const std::string goal = payload.value("goal", std::string());
            const size_t step = payload.value("step", size_t{1});
            const std::string tag = (goal.find("ALPHA") != std::string::npos) ? "A" : "B";
            {
                std::lock_guard lk(trace_mu);
                trace.push_back(tag + std::to_string(step));
            }
            if (step == 1) {
                return R"(<tool_call>{"name":"manage_plan","arguments":{"action":"create","steps":[{"id":"S1","title":"Langkah 1","worker_type":"notes"},{"id":"S2","title":"Langkah 2","worker_type":"notes"}]}}</tool_call>)";
            }
            if (step == 2) {
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","plan_step_id":"S1","brief":"Kerjakan S1"}}</tool_call>)";
            }
            if (step == 3) {
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","plan_step_id":"S2","brief":"Kerjakan S2"}}</tool_call>)";
            }
            return "<tool_call>{\"name\":\"finish_background\",\"arguments\":{\"status\":\"ok\",\"summary\":\"Selesai " + tag + "\"}}</tool_call>";
        });
        loop.set_background_worker([](const agent::WorkerTask& task, const agent::WorkerRoleConfig&,
                                      const std::shared_ptr<std::atomic<bool>>&) {
            agent::WorkerResult r;
            r.status = "ok";
            r.summary = "OK " + task.brief;
            return r;
        });

        // Hold SpeakerSlot while queueing both tasks so both are ready simultaneously before worker thread starts!
        agent::ThinkingLoop::Id id_a = 0, id_b = 0;
        {
            agent::ThinkingLoop::SpeakerSlot hold(loop);
            id_a = loop.schedule_background_task("Tugas ALPHA", "Tugas ALPHA", 1);
            id_b = loop.schedule_background_task("Tugas BETA", "Tugas BETA", 1);
        }
        check(id_a > 0 && id_b > 0, "failed to schedule tasks A & B");

        check(wait_for([&] {
            const auto tasks = loop.list_background_tasks(true);
            size_t done = 0;
            for (const auto& t : tasks) {
                if (t.status == "completed") ++done;
            }
            return done == 2;
        }), "round-robin tasks did not complete");

        // Verify strict 1-step round-robin alternation: A1, B1, A2, B2, A3, B3, A4, B4!
        check(trace.size() == 8, "expected 8 total steps across A and B, got " + std::to_string(trace.size()));
        check(trace[0] == "A1" && trace[1] == "B1" && trace[2] == "A2" && trace[3] == "B2",
              "expected round-robin interleaving A1,B1,A2,B2");
    }

    // 2. Urgency preemption + Pause / Resume / Cancel + Natural-Language System-Direction controls
    {
        agent::Conversation conv((dir / "controls").string());
        conv.set_context_length(4096);
        std::mutex trace_mu;
        std::vector<std::string> trace;

        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto payload = Json::parse(chat.messages.back().content);
            const std::string goal = payload.value("goal", std::string());
            const size_t step = payload.value("step", size_t{1});
            const std::string tag = (goal.find("URGENT") != std::string::npos) ? "U" : "L";
            {
                std::lock_guard lk(trace_mu);
                trace.push_back(tag + std::to_string(step));
            }
            if (step == 1) {
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","brief":"Kerjakan"}}</tool_call>)";
            }
            return "<tool_call>{\"name\":\"finish_background\",\"arguments\":{\"status\":\"ok\",\"summary\":\"Selesai " + tag + "\"}}</tool_call>";
        });
        loop.set_background_worker([](const agent::WorkerTask&, const agent::WorkerRoleConfig&,
                                      const std::shared_ptr<std::atomic<bool>>&) {
            agent::WorkerResult r;
            r.status = "ok";
            r.summary = "OK";
            return r;
        });

        agent::ThinkingLoop::Id id_low = 0, id_urg = 0, id_cancel = 0;
        {
            agent::ThinkingLoop::SpeakerSlot hold(loop);
            id_low = loop.schedule_background_task("Tugas LOW", "Tugas LOW", 1);
            id_urg = loop.schedule_background_task("Tugas URGENT", "Tugas URGENT", 5);
            id_cancel = loop.schedule_background_task("Tugas CANCEL", "Tugas CANCEL", 1);
            check(loop.pause_task(id_low), "pause_task(id_low) failed");
            check(loop.cancel_task(id_cancel), "cancel_task(id_cancel) failed");
        }

        // Wait until URGENT completes while LOW stays paused!
        check(wait_for([&] {
            for (const auto& t : loop.list_background_tasks(true)) {
                if (t.id == id_urg && t.status == "completed") return true;
            }
            return false;
        }), "URGENT task did not complete");

        // Verify LOW is still paused and CANCEL is cancelled
        for (const auto& t : loop.list_background_tasks(true)) {
            if (t.id == id_low) check(t.paused && t.status == "paused", "LOW task should remain paused");
            if (t.id == id_cancel) check(t.status == "cancelled", "CANCEL task should be cancelled");
        }
        // Verify URGENT ran first (U1, U2)
        check(trace.size() == 2 && trace[0] == "U1" && trace[1] == "U2", "URGENT task should run exclusively while LOW is paused");

        // 3) LLM-Controlled System-Direction: Speaker LLM complies via manage_tasks tool
        auto has_manage_tasks_tool = [](const machina::GenerateRequest& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            for (const auto& tool : chat.tools) {
                if (tool.name == "manage_tasks") return true;
            }
            return false;
        };

        // 3a) Resume LOW via Speaker LLM calling manage_tasks(action="resume")
        int resume_calls = 0;
        auto t_res = conv.begin("Lanjutkan tugas #" + std::to_string(id_low), 4096);
        auto r_res = loop.respond(t_res, [&](const machina::GenerateRequest& req) -> std::string {
            ++resume_calls;
            if (resume_calls == 1) {
                check(has_manage_tasks_tool(req), "expected manage_tasks tool on system-direction turn");
                return "<tool_call>" + Json{{"name","manage_tasks"},
                            {"arguments",{{"action","resume"},{"task_id",id_low}}}}.dump() + "</tool_call>";
            }
            return Json{{"type","public"},{"text","Oke, tugas LOW sudah kulanjutkan lagi."}}.dump();
        });
        check(resume_calls == 2, "expected 2 Speaker passes for manage_tasks compliance");
        check(loop.snapshot().last_route == "multitask-directive", "expected multitask-directive route");
        check(r_res.find("kulanjutkan") != std::string::npos, "expected persona resume response");
        conv.acknowledge(t_res.event, r_res, true);

        check(wait_for([&] {
            for (const auto& t : loop.list_background_tasks(true)) {
                if (t.id == id_low && t.status == "completed") return true;
            }
            return false;
        }), "resumed LOW task did not complete");

        // 3b) Schedule new background task via Speaker LLM calling manage_tasks(action="schedule")
        int sched_calls = 0;
        auto t_sched = conv.begin("Kerjakan di latar belakang: Riset misi Europa Clipper", 4096);
        auto r_sched = loop.respond(t_sched, [&](const machina::GenerateRequest& req) -> std::string {
            ++sched_calls;
            if (sched_calls == 1) {
                check(has_manage_tasks_tool(req), "expected manage_tasks tool on schedule turn");
                return "<tool_call>" + Json{{"name","manage_tasks"},
                            {"arguments",{{"action","schedule"},{"goal","Riset misi Europa Clipper"},{"urgency",1}}}}.dump() + "</tool_call>";
            }
            return Json{{"type","public"},{"text","Siap, riset Europa Clipper sudah kumasukkan ke antrean latar belakang."}}.dump();
        });
        check(sched_calls == 2, "expected 2 Speaker passes for schedule compliance");
        check(loop.snapshot().last_route == "multitask-schedule", "expected multitask-schedule route");
        conv.acknowledge(t_sched.event, r_sched, true);

        // Find the Europa Clipper task id
        int64_t id_europa = 0;
        for (const auto& t : loop.list_background_tasks(true)) {
            if (t.goal.find("Europa Clipper") != std::string::npos) id_europa = t.id;
        }
        check(id_europa > 0, "expected Europa Clipper task to be scheduled in Voluntas");

        // 3c) Check status via Speaker LLM calling manage_tasks(action="status")
        int stat_calls = 0;
        std::string pass2_sys;
        auto t_stat = conv.begin("Status tugas", 4096);
        auto r_stat = loop.respond(t_stat, [&](const machina::GenerateRequest& req) -> std::string {
            ++stat_calls;
            if (stat_calls == 1) {
                check(has_manage_tasks_tool(req), "expected manage_tasks tool on status turn");
                return "<tool_call>" + Json{{"name","manage_tasks"},
                            {"arguments",{{"action","status"}}}}.dump() + "</tool_call>";
            }
            pass2_sys = std::get<machina::ChatInput>(req.input).messages.front().content;
            return Json{{"type","public"},{"text","Semua tugas tercatat rapi, termasuk Europa Clipper."}}.dump();
        });
        check(stat_calls == 2, "expected 2 Speaker passes for status compliance");
        check(loop.snapshot().last_route == "multitask-status", "expected multitask-status route");
        check(pass2_sys.find("Europa Clipper") != std::string::npos,
              "expected pass-2 system prompt to include real status report");
        conv.acknowledge(t_stat.event, r_stat, true);

        // 4) Persona Resistance: Speaker LLM refuses a cancel command directly without calling manage_tasks
        const size_t tasks_before_refuse = loop.list_background_tasks(true).size();
        int refuse_calls = 0;
        auto t_refuse = conv.begin("Batalkan tugas #" + std::to_string(id_europa) + " sekarang juga!", 4096);
        auto r_refuse = loop.respond(t_refuse, [&](const machina::GenerateRequest& req) -> std::string {
            ++refuse_calls;
            check(has_manage_tasks_tool(req), "expected manage_tasks tool to be offered before persona decision");
            return Json{{"type","public"},{"text","Tidak mau, riset Europa Clipper ini terlalu menarik untuk kubatalkan."}}.dump();
        });
        check(refuse_calls == 1, "expected 1 Speaker pass when persona refuses directly");
        check(loop.snapshot().last_route == "system-direction-persona",
              "expected system-direction-persona route on refusal, got " + loop.snapshot().last_route);
        check(r_refuse.find("Tidak mau") != std::string::npos, "expected refusal text from Speaker");
        conv.acknowledge(t_refuse.event, r_refuse, true);

        // Verify zero side effects: Europa Clipper is NOT cancelled!
        bool europa_still_not_cancelled = false;
        for (const auto& t : loop.list_background_tasks(true)) {
            if (t.id == id_europa && t.status != "cancelled") europa_still_not_cancelled = true;
        }
        check(europa_still_not_cancelled, "refused cancel command must NOT cancel task in Voluntas");

        // 4b) Persona Resistance on schedule: Speaker refuses to queue an unwanted background task
        auto t_refuse_sched = conv.begin("Kerjakan di latar belakang: spam 1000 pesan kosong", 4096);
        auto r_refuse_sched = loop.respond(t_refuse_sched, [&](const machina::GenerateRequest&) -> std::string {
            return Json{{"type","public"},{"text","Ogah ah, aku tidak mau mengerjakan spam."}}.dump();
        });
        check(loop.snapshot().last_route == "system-direction-persona", "expected persona resistance route");
        check(loop.list_background_tasks(true).size() == tasks_before_refuse,
              "refused schedule command must NOT create any task in Voluntas");
        conv.acknowledge(t_refuse_sched.event, r_refuse_sched, true);
    }

    std::filesystem::remove_all(dir);
    std::cout << "agent-multitask-tests passed\n";
    return 0;
}
