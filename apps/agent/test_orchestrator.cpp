#include "thinking.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace simulacrum;
namespace fs = std::filesystem;
namespace v = consilium::voluntas;
using memoria::Json;

static void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temp {
    fs::path path = fs::temp_directory_path() / ("sim-orch-" + std::to_string(getpid()) +
                    "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { check(fs::create_directory(path), "temp"); }
    ~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};

int main() try {
    Temp tmp;
    const auto gcfg = tmp.path / "grounding.json";
    const auto mcfg = tmp.path / "memory.json";
    std::ofstream(gcfg) << R"({"enabled":true,"ask_on_gap":true})";
    std::ofstream(mcfg) << R"({
        "enabled": true,
        "segment_turns": 20,
        "max_active_episodes": 8,
        "recall_history": true,
        "recall_episodes": true,
        "natural_statements": true
    })";
    check(setenv("SIMULACRUM_GROUNDING_CONFIG", gcfg.c_str(), 1) == 0, "grounding env");
    check(setenv("SIMULACRUM_MEMORY_CONFIG", mcfg.c_str(), 1) == 0, "memory env");

    const auto storage = (tmp.path / "agent").string();
    agent::Conversation conv(storage);

    // Seed an explicit fact so built-in worker recall can retrieve it.
    {
        auto seed = conv.begin("Catat: Proyek Helios-9 memiliki batas baterai 45W dan kode HELIOS-SAFE-774.", 4096);
        conv.acknowledge(seed.event, "Baik, dicatat.", true);
    }

    // Open direct Voluntas SQLite inspection handle.
    v::SqliteAgendaStore agenda_db;
    check(agenda_db.open((tmp.path / "agent/voluntas/agenda.sqlite").string()), "open voluntas db");

    // 1. Parent WaitingChildren + Child depends_on + Anti-leak validation + Private History Links
    {
        int orch_step = 0;
        v::IntentionId first_child_id = 0;
        bool saw_parent_waiting_children = false;
        bool saw_last_step_narrowed = false;

        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            ++orch_step;
            if (orch_step == 1) {
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"retrieval","brief":"Cari spesifikasi Helios-9","ref_ids":["ref-1"]}}</tool_call>)";
            }
            if (orch_step == 2) {
                check(first_child_id > 0, "first_child_id must be recorded before step 2");
                return "<tool_call>{\"name\":\"dispatch_worker\",\"arguments\":{\"worker_type\":\"analysis\",\"brief\":\"Hitung margin daya\",\"depends_on\":[" +
                       std::to_string(first_child_id) + "]}}</tool_call>";
            }
            if (orch_step == 3) {
                // Step 3 of 4: dispatch_worker still allowed; dispatch one more to reach last step (4/4).
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"analysis","brief":"Verifikasi kode darurat"}}</tool_call>)";
            }
            // Step 4 of 4 (compact orchestrator max_iterations = 4): last-step narrowing must hide dispatch_worker!
            check(chat.tools.size() == 1 && chat.tools.front().name == "report_to_speaker",
                  "last-step narrowing must expose only report_to_speaker");
            saw_last_step_narrowed = true;
            return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Batas baterai 45W dengan kode HELIOS-SAFE-774.","evidence_ids":["ref-1"],"grounding_status":"grounded","open_gaps":["jadwal rilis 2.0"]}}</tool_call>)";
        });

        auto turn = conv.begin("Analisis batas baterai dan kode darurat Proyek Helios-9?", 4096);
        agent::OrchestrationRequest oreq;
        oreq.input = "Analisis batas baterai dan kode darurat Proyek Helios-9?";
        oreq.goal = "Verifikasi batas baterai dan kode darurat Helios-9";
        oreq.reason = "need_multi_source";
        oreq.ref_ids = {"ref-1"};

        auto report = loop.orchestrate(turn, oreq, {}, [&](const agent::WorkerTask& task,
                                                           const agent::WorkerRoleConfig&,
                                                           const std::shared_ptr<std::atomic<bool>>&) {
            const auto parent = agenda_db.get(task.parent_id);
            if (parent && parent->status == v::IntentionStatus::WaitingChildren) {
                saw_parent_waiting_children = true;
            }
            if (first_child_id == 0) {
                first_child_id = task.voluntas_id;
            }
            agent::WorkerResult res;
            res.status = "ok";
            res.summary = "Hasil worker " + task.worker_type;
            res.facts = {
                {"Batas baterai Helios-9 adalah 45W", "atomic", "ref-1", "user_fact", "public"},
                {"Hipotesis liar tidak terverifikasi", "atomic", "ref-h", "hypothesis", "public"},
                {"Catatan rahasia privat internal", "history", "ref-p", "user_fact", "private"}
            };
            res.evidence_ids = {"ref-1"};
            return res;
        });

        check(saw_parent_waiting_children, "parent AgendaItem never transitioned to WaitingChildren");
        check(saw_last_step_narrowed, "last-step tool narrowing was not exercised");
        check(report.status == "ok" && report.grounding_status == "grounded", "orchestrator report status");
        check(report.child_voluntas_ids.size() == 3, "expected 3 child workers");
        check(report.verified_evidence.size() == 1 &&
              report.verified_evidence.front().text.find("45W") != std::string::npos,
              "hypothesis or private fact leaked into verified_evidence");
        check(report.open_gaps.size() == 1 && report.open_gaps.front() == "jadwal rilis 2.0",
              "open_gaps missing");

        // Verify Voluntas parent & child dependencies and closed states.
        const auto parent_item = agenda_db.get(report.parent_voluntas_id);
        check(parent_item && parent_item->status == v::IntentionStatus::Completed,
              "parent AgendaItem not Completed");
        const auto child2 = agenda_db.get(report.child_voluntas_ids[1]);
        check(child2 && child2->parent_id == report.parent_voluntas_id &&
              child2->depends_on.size() == 1 && child2->depends_on[0] == first_child_id &&
              child2->status == v::IntentionStatus::Completed,
              "child #2 parent_id or depends_on mismatch in Voluntas");

        // Verify Consilium History links (delegates_to, reports_to, assists) and private isolation.
        const auto all_hist = conv.session_history(true);
        const auto pub_hist = conv.session_history(false);
        check(std::none_of(pub_hist.begin(), pub_hist.end(), [](const auto& e) {
            return e.route == "orchestrator" || e.route.rfind("worker:", 0) == 0;
        }), "private Orchestrator/Worker entries leaked into public session_history");

        const auto orch_it = std::find_if(all_hist.begin(), all_hist.end(), [&](const auto& e) {
            return e.route == "orchestrator" && e.voluntas_id == report.parent_voluntas_id;
        });
        check(orch_it != all_hist.end() && orch_it->visibility == "private",
              "Orchestrator history entry missing or not private");
        check(std::any_of(orch_it->links.begin(), orch_it->links.end(), [&](const auto& lk) {
            return lk.relation == "assists" && lk.target_event_id == turn.event;
        }), "Orchestrator missing assists link to turn");
        check(std::any_of(orch_it->links.begin(), orch_it->links.end(), [](const auto& lk) {
            return lk.relation == "delegates_to";
        }), "Orchestrator missing delegates_to link to child worker");

        const auto worker_it = std::find_if(all_hist.begin(), all_hist.end(), [&](const auto& e) {
            return e.route == "worker:retrieval" && e.voluntas_id == first_child_id;
        });
        check(worker_it != all_hist.end() && worker_it->visibility == "private",
              "Worker history entry missing or not private");
        check(std::any_of(worker_it->links.begin(), worker_it->links.end(), [&](const auto& lk) {
            return lk.relation == "reports_to" && lk.target_event_id == orch_it->event_id;
        }), "Worker missing reports_to link to parent Orchestrator");

        conv.acknowledge(turn.event, "Selesai.", true);
    }

    // 2. Background mode (finish_background + proposals)
    {
        agent::ThinkingLoop loop(conv, 4096, [](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(std::any_of(chat.tools.begin(), chat.tools.end(), [](const auto& t) {
                return t.name == "finish_background";
            }), "background mode must expose finish_background");
            check(std::none_of(chat.tools.begin(), chat.tools.end(), [](const auto& t) {
                return t.name == "report_to_speaker";
            }), "background mode must not expose report_to_speaker");
            return R"(<tool_call>{"name":"finish_background","arguments":{"status":"ok","summary":"Pemeliharaan latar selesai","proposals":[{"action":"consolidate","topic":"Helios-9"}]}}</tool_call>)";
        });
        agent::Turn dummy;
        dummy.event = "bg-1";
        agent::OrchestrationRequest bg;
        bg.background = true;
        bg.goal = "Ringkas pemeliharaan latar";
        auto rep = loop.orchestrate(dummy, bg);
        check(rep.status == "ok" && rep.proposals.size() == 1, "background proposals missing");
    }

    // 3. Cascade Cancellation: cancelling during child worker cancels BOTH child and parent cleanly!
    {
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        agent::ThinkingLoop loop(conv, 4096, [](const machina::GenerateRequest&) -> std::string {
            return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"analysis","brief":"Kerjakan tugas yang akan dibatalkan"}}</tool_call>)";
        });
        auto turn = conv.begin("Apa batas baterai Proyek Helios-9?", 4096);
        agent::OrchestrationRequest oreq;
        oreq.input = "Apa batas baterai Proyek Helios-9?";
        oreq.goal = "Uji pembatalan berantai";
        oreq.reason = "need_analysis";
        auto rep = loop.orchestrate(turn, oreq, cancel, [&](const agent::WorkerTask&,
                                                            const agent::WorkerRoleConfig&,
                                                            const std::shared_ptr<std::atomic<bool>>&) {
            cancel->store(true);
            agent::WorkerResult res;
            res.status = "cancelled";
            return res;
        });
        check(rep.status == "cancelled", "expected cancelled orchestrator report");
        const auto parent = agenda_db.get(rep.parent_voluntas_id);
        check(parent && parent->status == v::IntentionStatus::Cancelled,
              "parent AgendaItem not Cancelled on cascade cancel");
        check(rep.child_voluntas_ids.size() == 1, "expected 1 cancelled child");
        const auto child = agenda_db.get(rep.child_voluntas_ids.front());
        check(child && child->status == v::IntentionStatus::Cancelled,
              "child AgendaItem not Cancelled on cascade cancel");
        v::AgendaFilter open_children;
        open_children.parent_id = rep.parent_voluntas_id;
        open_children.open_only = true;
        check(agenda_db.list(open_children).empty(), "orphan open child remained after cascade cancel");
        conv.acknowledge(turn.event, "", false);
    }

    // 4. End-to-end Speaker request_orchestrator -> Orchestrator -> built-in Worker -> Speaker
    {
        int orch_calls = 0;
        int worker_calls = 0;
        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            if (req.session_id == agent::Orchestrator::kOrchestratorSession) {
                ++orch_calls;
                if (orch_calls == 1) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"analysis","brief":"Cari kode darurat Helios-9"}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Kode darurat Helios-9 adalah HELIOS-SAFE-774.","evidence_ids":[],"grounding_status":"grounded"}}</tool_call>)";
            }
            ++worker_calls;
            if (worker_calls == 1) {
                return R"(<tool_call>{"name":"recall","arguments":{"query":"Helios-9"}}</tool_call>)";
            }
            return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"ok","summary":"Ditemukan kode HELIOS-SAFE-774"}}</tool_call>)";
        });
        auto turn = conv.begin("Apa kode darurat Proyek Helios-9?", 4096);
        int speaker_pass = 0;
        auto reply = loop.respond(turn, [&](const machina::GenerateRequest& req) -> std::string {
            ++speaker_pass;
            const auto& chat = std::get<machina::ChatInput>(req.input);
            if (speaker_pass == 1) {
                return R"(<tool_call>{"name":"request_orchestrator","arguments":{"goal":"Verifikasi kode darurat Helios-9","reason":"need_verification"}}</tool_call>)";
            }
            check(chat.messages.front().content.find("HELIOS-SAFE-774") != std::string::npos,
                  "Orchestrator conclusion not passed to Speaker pass 2");
            return R"({"type":"public","text":"Kode daruratnya adalah HELIOS-SAFE-774."})";
        });
        check(orch_calls == 2 && worker_calls == 2 && speaker_pass == 2,
              "unexpected call counts in end-to-end 3-layer flow");
        check(reply.find("HELIOS-SAFE-774") != std::string::npos, "end-to-end reply mismatch");
        conv.acknowledge(turn.event, reply, true);
    }

    // 5. Adaptive concurrency: sequential locally, parallel up to max_parallel_workers on openai_api/standard
    {
        auto run_batch = [&](bool parallel_backend, size_t ctx_len) -> int {
            conv.set_parallel_workers(parallel_backend);
            conv.set_context_length(ctx_len);
            int step = 0;
            std::atomic<int> active{0};
            std::atomic<int> peak{0};
            agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest&) -> std::string {
                ++step;
                if (step == 1) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"tasks":[
                        {"worker_type":"retrieval","brief":"Cari subsistem A"},
                        {"worker_type":"retrieval","brief":"Cari subsistem B"},
                        {"worker_type":"analysis","brief":"Analisis batas baterai"}
                    ]}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Batch selesai","evidence_ids":[],"grounding_status":"grounded"}}</tool_call>)";
            });
            auto t = conv.begin("Analisis paralel Proyek Helios-9?", 4096);
            agent::OrchestrationRequest oreq;
            oreq.input = "Analisis paralel Proyek Helios-9?";
            oreq.goal = "Uji konkurensi adaptif";
            oreq.reason = "need_multi_source";
            auto rep = loop.orchestrate(t, oreq, {}, [&](const agent::WorkerTask&,
                                                         const agent::WorkerRoleConfig&,
                                                         const std::shared_ptr<std::atomic<bool>>&) {
                int cur = ++active;
                int prev = peak.load();
                while (cur > prev && !peak.compare_exchange_weak(prev, cur)) {}
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
                --active;
                agent::WorkerResult res;
                res.status = "ok";
                res.summary = "OK";
                return res;
            });
            check(rep.status == "ok" && rep.child_voluntas_ids.size() == 3, "batch did not execute 3 children");
            conv.acknowledge(t.event, "", false);
            return peak.load();
        };

        const int peak_local = run_batch(false, 32768);
        check(peak_local == 1, "local backend must run workers sequentially (peak=1)");
        const int peak_compact = run_batch(true, 4096);
        check(peak_compact == 1, "compact profile max_parallel_workers=1 must run sequentially");
        const int peak_api_std = run_batch(true, 32768);
        check(peak_api_std >= 2 && peak_api_std <= 3,
              "openai_api + standard profile must run workers in parallel (2..3)");
    }

    // 6. Adaptive Draft Plan (manage_plan + plan_step_id + expanded iterations on compact + unfinished open_gaps)
    {
        conv.set_parallel_workers(false);
        conv.set_context_length(4096); // compact profile: base max_iterations=4, max_plan_iterations=10
        int step_num = 0;
        bool saw_plan_in_payload = false;
        bool saw_slim_old_result = false;
        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            ++step_num;
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto payload = Json::parse(chat.messages.back().content);
            if (step_num == 1) {
                return R"(<tool_call>{"name":"manage_plan","arguments":{"action":"create","steps":[
                    {"id":"S1","title":"Tulis Bab 1","worker_type":"notes"},
                    {"id":"S2","title":"Tulis Bab 2","worker_type":"notes"},
                    {"id":"S3","title":"Tulis Bab 3","worker_type":"notes"},
                    {"id":"S4","title":"Tulis Bab 4","worker_type":"notes"},
                    {"id":"S5","title":"Lampiran opsional","worker_type":"notes"}
                ]}}</tool_call>)";
            }
            if (payload.contains("plan") && payload.at("plan").is_array() && payload.at("plan").size() >= 5) {
                saw_plan_in_payload = true;
            }
            if (step_num == 2) {
                check(payload.at("max_steps").get<size_t>() == 8, "expected adaptive max_steps=8 for 5-step plan");
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","plan_step_id":"S1","brief":"Bab 1"}}</tool_call>)";
            }
            if (step_num == 3) {
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","plan_step_id":"S2","brief":"Bab 2"}}</tool_call>)";
            }
            if (step_num == 4) {
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","plan_step_id":"S3","brief":"Bab 3"}}</tool_call>)";
            }
            if (step_num == 5) {
                // On step 5 (past base compact max_iterations=4!), worker_results[0] must be compacted (no verified_facts)!
                const auto& wr = payload.at("worker_results");
                if (wr.size() == 3 && !wr[0].contains("verified_facts") && wr[0].value("plan_step_id", "") == "S1") {
                    saw_slim_old_result = true;
                }
                return R"(<tool_call>{"name":"manage_plan","arguments":{"action":"skip_step","step_id":"S5"}}</tool_call>)";
            }
            // Leave S4 intentionally pending to verify automatic open_gaps surfacing!
            return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Bab 1-3 selesai: [[N-000001:L1-L9]]","evidence_ids":["N-000001"],"grounding_status":"grounded"}}</tool_call>)";
        });

        auto t = conv.begin("Tulis cerita 4 bab dengan rencana bertahap.", 4096);
        agent::OrchestrationRequest oreq;
        oreq.input = "Tulis cerita 4 bab dengan rencana bertahap.";
        oreq.goal = "Uji adaptive draft plan";
        oreq.reason = "long_horizon_plan";
        auto rep = loop.orchestrate(t, oreq, {}, [](const agent::WorkerTask& task,
                                                    const agent::WorkerRoleConfig&,
                                                    const std::shared_ptr<std::atomic<bool>>&) {
            agent::WorkerResult r;
            r.status = "ok";
            r.summary = "Selesai " + task.brief + " [[N-000001:L1-L3]]";
            r.evidence_ids = {"N-000001"};
            r.facts.push_back({"Fakta " + task.brief, "notes", "N-000001", "user_note", "public"});
            return r;
        });
        check(rep.status == "ok" && step_num == 6, "draft plan should exceed base compact max_iterations=4");
        check(saw_plan_in_payload, "plan was not injected into Orchestrator user_payload");
        check(saw_slim_old_result, "older completed worker_results were not compacted");
        check(rep.plan.size() == 5, "expected 5 plan steps in report");
        check(rep.plan[0].status == "done" && rep.plan[0].output_ref == "[[N-000001:L1-L3]]", "S1 status/output_ref mismatch");
        check(rep.plan[3].status == "pending", "S4 should remain pending");
        check(rep.plan[4].status == "skipped", "S5 should be skipped");
        check(std::any_of(rep.open_gaps.begin(), rep.open_gaps.end(), [](const std::string& g) {
            return g.find("S4") != std::string::npos;
        }), "unfinished pending plan step S4 must be surfaced in open_gaps");
        conv.acknowledge(t.event, "", false);
    }

    std::cout << "PASS agent-orchestrator\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
