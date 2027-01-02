#include "ui_bridge.hpp"
#include "drives.hpp"
#include "intent_selection.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <iostream>
#include <unistd.h>

using namespace simulacrum;
namespace fs = std::filesystem;

static void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temp {
    fs::path path = fs::temp_directory_path()/("sim-grounding-"+std::to_string(getpid()));
    Temp() { check(fs::create_directory(path),"temp"); }
    ~Temp() { std::error_code ec; fs::remove_all(path,ec); }
};

static void check_persona_selection() {
    using consilium::detail::select_input_intent;
    const std::vector<std::string> candidates{"chat.tidak_tahu","chat.reason","task.plan","task.delegate"};
    for (double x : {0.0, 1.0}) {
        const std::map<std::string,double> traits{
            {"curiosity",x}, {"independence",x}, {"persistence",x},
            {"pride",x}, {"optimism",x}, {"humility",1-x}};
        auto choice = select_input_intent(candidates, traits, true, 0, 0.2, 0.35, 0.5, 0);
        check(choice.winner == (x==0 ? "chat.tidak_tahu" : "task.plan"), "persona sensitivity");
        auto guarded = select_input_intent({"chat.tidak_tahu"}, traits, true, 1, 0, 0, 1, 0);
        check(guarded.winner=="chat.tidak_tahu", "traits cannot create missing candidates");
    }
}

int main() try {
    check_persona_selection();
    Temp tmp;
    const auto config = tmp.path/"grounding.json";
    check(setenv("SIMULACRUM_GROUNDING_CONFIG",config.c_str(),1)==0,"config path");
    std::ofstream(config) << R"({"enabled":false})";
    {
        agent::Conversation baseline((tmp.path/"off").string());
        auto hello = baseline.begin("halo",4096);
        check(hello.intents.at(0)=="chat.chitchat","disabled intent");
        check(baseline.cognitive_snapshot().top_emotion=="amusement","disabled emotion");
        baseline.acknowledge(hello.event,"Halo!",true);
    }
    std::ofstream(config) << R"({"enabled":true,"ask_on_gap":false})";
    for (const std::string mode : {"complex", "native", "simple", "personal", "failure", "timeout"}) {
        agent::Conversation fresh((tmp.path/mode).string());
        const bool complex = mode!="simple" && mode!="personal";
        const auto turn = fresh.begin(complex ? "Hitung 2 + 2. Periksa dua skenario. Jelaskan hasilnya."
                                             : mode=="simple" ? "Hitung 2 + 2" : "Siapa nama saya?",4096);
        auto active = [&](const std::string& key) {
            return std::find(turn.intents.begin(), turn.intents.end(), key) != turn.intents.end();
        };
        check(active("chat.tidak_tahu"), "memory miss must remain active");
        if (complex) check(active("task.plan") && active("task.delegate") && active("chat.reason"),
                           "missing input task candidates");
        int calls = 0;
        std::atomic<int64_t> active_ms{0};
        agent::ThinkingLoop handler(fresh,4096,[&](const auto& req) -> std::string {
            ++calls;
            const auto& chat = std::get<machina::ChatInput>(req.input);
            if (mode=="failure") throw std::runtime_error("analysis failed");
            check(chat.tools.size()==1, "input task tools");
            const auto& tool = chat.tools.front().name;
            if (calls==1 && mode=="timeout") active_ms = agent::Orchestrator::default_timeout_ms;
            if (calls==1 && mode=="native" && tool=="manage_plan") {
                active_ms = 61000; // One generation may exceed the old one-minute limit.
                return R"(<tool_call>
<function=manage_plan>
<parameter=action>
create
</parameter>
<parameter=steps_text>
[analysis] Periksa jumlah
</parameter>
</function>
</tool_call>)";
            }
            if (calls==1 && tool=="manage_plan")
                return R"(<tool_call>{"name":"manage_plan","arguments":{"action":"create","steps_text":"[analysis] Periksa jumlah"}}</tool_call>)";
            if (calls==2 && tool=="dispatch_worker")
                return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"analysis","brief":"Jumlahkan"}}</tool_call>)";
            if (calls==3 && tool=="finish_worker") {
                check(chat.messages.back().content.find("2 + 2")!=std::string::npos,"missing input");
                return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"ok","summary":"Empat"}}</tool_call>)";
            }
            check(calls==4 && tool=="report_to_speaker","wrong delegation");
            if (mode=="native")
                return R"(<tool_call><function=report_to_speaker><parameter=conclusion>Empat</parameter><parameter=evidence_ids>[]</parameter><parameter=grounding_status>grounded</parameter></function></tool_call>)";
            return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Empat","grounding_status":"grounded","evidence_ids":[]}}</tool_call>)";
        }, {{},[&]{ return active_ms.load(); },{}});
        auto reply = handler.respond(turn,[&](const auto& req) {
            const auto& sys = std::get<machina::ChatInput>(req.input).messages.front().content;
            if (complex) check(sys.find("Empat")!=std::string::npos,"missing report");
            return std::string(R"({"type":"public","text":"Empat"})");
        });
        const bool failed = mode=="failure" || mode=="timeout";
        check(calls == (failed ? 1 : complex ? 4 : 0), "wrong Orchestrator count");
        if (failed) check(reply.find("belum berhasil")!=std::string::npos,"analysis failure");
        else if (mode=="personal") check(reply!="Empat" && handler.snapshot().last_route=="memory-miss","personal fact");
        else check(reply=="Empat" && handler.snapshot().last_route==(complex?"orchestrator-input":"input-reason"),mode.c_str());
        fresh.acknowledge(turn.event,reply,true);
    }
    {
        agent::Conversation quiet((tmp.path/"quiet").string());
        agent::ThinkingLoop loop(quiet,4096,[](const auto&) -> std::string {
            throw std::runtime_error("unexpected assistance");
        });
        auto turn=quiet.begin("Siapa pemilik kebun?",4096);
        check(quiet.cognitive_snapshot().last_expression=="lam.epistemic_hesitation",
              "ask_on_gap=false behavior pattern");
        auto text=loop.respond(turn,[](const auto&) { return R"({"type":"public","text":"contoh"})"; });
        check(text.find("tidak tahu")!=std::string::npos && text.find('?')==std::string::npos,
              "ask_on_gap=false");
        quiet.acknowledge(turn.event,text,true);
        check(quiet.cognitive_snapshot().curiosity_emotion==0,"disabled curiosity");
        auto qgreet = quiet.begin("halo",4096);
        check(qgreet.intents.at(0)=="chat.greeting_unknown","quiet greeting intent");
        check(quiet.cognitive_snapshot().last_expression=="lam.brief_greeting",
              "ask_on_gap=false brief greeting pattern");
        auto qgtext = loop.respond(qgreet,[](const auto&) {
            return R"({"type":"public","text":"Halo Budi!"})";
        });
        check(qgtext=="Halo." && qgtext.find('?')==std::string::npos,
              "ask_on_gap=false greeting should stay brief");
        quiet.acknowledge(qgreet.event,qgtext,true);
    }
    std::ofstream(config) << R"({"enabled":true})";
    {
        // Stage 2B (Behavior::Motivation fatigue) gates Stage 3 Final Consilium chat.ask_gap.
        const auto tired_root = tmp.path/"tired";
        { agent::Conversation init(tired_root.string()); }
        {
            using namespace consilium::behavior::detail;
            using namespace std::chrono;
            const auto wall_now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
            const auto mono_now = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
            const int64_t two_hours_ms = 2LL * 60 * 60 * 1000;
            DriveTime clock_now{wall_now - two_hours_ms, mono_now - two_hours_ms};
            persona::PersonaState ps{};
            ps.personality.traits = {{"curiosity", 0.5}, {"warmth", 0.5}};
            Motivation mot((tired_root/"behavior/drives.sqlite").string(), ps, [&]{ return clock_now; });
            mot.thinking(true);
            clock_now.wall_ms = wall_now;
            clock_now.mono_ms = mono_now;
            mot.thinking(false);
            check(mot.snapshot().rest >= 0.8, "seeded fatigue rest >= 0.8");
        }
        agent::Conversation tired(tired_root.string());
        agent::ThinkingLoop tired_loop(tired,4096,[](const auto&) -> std::string {
            throw std::runtime_error("unexpected assistance when fatigued");
        });
        auto turn = tired.begin("Siapa pemilik kebun?",4096);
        auto snap = tired.cognitive_snapshot();
        check(snap.rest >= 0.8, "loaded fatigue rest >= 0.8");
        check(std::find(turn.intents.begin(),turn.intents.end(),"chat.ask_gap")==turn.intents.end(),
              "fatigue did not suppress chat.ask_gap");
        check(snap.last_expression=="lam.epistemic_hesitation",
              "fatigue did not select non-asking hesitation pattern");
        auto text = tired_loop.respond(turn,[](const auto&) {
            return R"({"type":"public","text":"Jawaban karangan"})";
        });
        check(text.find("tidak tahu")!=std::string::npos && text.find('?')==std::string::npos,
              "fatigue still asked follow-up");
        tired.acknowledge(turn.event,text,true);
        auto tgreet = tired.begin("halo",4096);
        check(tgreet.intents.at(0)=="chat.greeting_unknown","tired greeting intent");
        check(tired.cognitive_snapshot().last_expression=="lam.brief_greeting",
              "fatigue did not select brief greeting");
        auto tgtext = tired_loop.respond(tgreet,[](const auto&) {
            return R"({"type":"public","text":"Halo teman lama!"})";
        });
        check(tgtext=="Halo." && tgtext.find('?')==std::string::npos,
              "fatigue greeting should stay brief");
        tired.acknowledge(tgreet.event,tgtext,true);
    }
    agent::Conversation c((tmp.path/"on").string());
    agent::ThinkingLoop loop(c,4096,[](const auto&) -> std::string {
        throw std::runtime_error("unexpected Thinking assistance");
    });
    auto miss = [&](const std::string& input, bool ask=false, bool complete=true) {
        auto turn = c.begin(input,4096);
        check(turn.intents.at(0)=="chat.tidak_tahu","missing primary intent");
        auto state = c.cognitive_snapshot();
        check(state.last_intent=="chat.tidak_tahu","status intent");
        check(state.last_expression==(ask ? "lam.curious_uncertainty" : "lam.epistemic_hesitation"),
              "behavior pattern selection");
        // Curiosity can dominate after a question. The negative confusion component remains active.
        check(turn.stimulated && state.negative>0,"confusion stimulus");
        if (state.curiosity_emotion==0) check(state.top_emotion=="confusion","initial confusion");
        auto text = loop.respond(turn,[](const auto& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(chat.tools.empty(),"tools on miss");
            check(chat.messages.front().content.find("tidak tahu")!=std::string::npos,"instruction");
            return R"({"type":"public","text":"Jawaban karangan"})";
        });
        check(text.find("tidak tahu")!=std::string::npos &&
              text.find("karangan")==std::string::npos,"unsupported answer");
        check(loop.snapshot().last_route=="memory-miss","route");
        check(agent::format_status_report(state,loop.snapshot()).find("intent=chat.tidak_tahu")!=std::string::npos,
              "missing intent in /status");
        check((text.find('?')!=std::string::npos)==ask,"follow-up policy");
        c.acknowledge(turn.event,text,complete);
    };
    miss("Langit sore ini ungu");
    check(c.cognitive_snapshot().curiosity_emotion==0,"statement opened gap");
    auto before = c.cognitive_snapshot();
    miss("Siapa pemilik kebun?",true);
    auto after = c.cognitive_snapshot();
    check(after.curiosity_emotion>before.curiosity_emotion && after.curiosity>before.curiosity,
          "curiosity emotion and drive");
    miss("Halo, siapa pemilik kebun?",true);
    miss("Saya tidak tahu");
    check(c.cognitive_snapshot().facts==0,"decline learned");
    miss("Kapan festival melati?",true,false);
    miss("besok");
    check(c.cognitive_snapshot().facts==0,"partial question learned");
    miss("Di mana pelabuhan?",true);
    auto other = c.begin("Hari ini cerah",4096);
    int calls=0;
    auto reply=loop.respond(other,[&](const auto&) {
        if (++calls==1) return R"({"type":"public","text":"skip"})";
        return R"({"type":"public","text":"Bukan jawaban"})";
    });
    c.acknowledge(other.event,reply,true);
    check(calls==2 && c.cognitive_snapshot().facts==0,"topic change learned");
    miss("Siapa perancang jembatan?",true);
    auto cancelled=c.begin("Adi",4096);
    auto aborted=loop.respond(cancelled,[](const auto&) {
        return R"({"type":"public","text":"answer"})";
    });
    c.acknowledge(cancelled.event,aborted,false);
    check(c.cognitive_snapshot().facts==0,"cancelled answer saved");
    miss("Siapa pendiri klub?",true);
    c.clear();
    miss("Dina");
    check(c.cognitive_snapshot().facts==0,"question survived clear");
    miss("bandingkan dua usulan ini dan pilih satu");
    miss("Catat: kode anggrek NILA47");
    check(c.cognitive_snapshot().facts==1,"note not saved");
    miss("Siapa penemu teleskop?",true);
    auto answer=c.begin("Lensa47",4096);
    auto thanks=loop.respond(answer,[](const auto& req) {
        const auto& chat=std::get<machina::ChatInput>(req.input);
        check(chat.messages.size()==2 && chat.messages.back().content.find("teleskop")!=std::string::npos,
              "classifier lost question");
        return R"({"type":"public","text":"answer"})";
    });
    check(loop.snapshot().last_route=="gap-answer" && c.cognitive_snapshot().facts==1,"premature save");
    c.acknowledge(answer.event,thanks,true);
    c.acknowledge(answer.event,thanks,true);
    check(c.cognitive_snapshot().facts==2,"automatic answer not saved exactly once");
    c.clear();
    auto recalled=c.begin("Siapa penemu teleskop?",4096);
    check(recalled.speaker.messages.back().content.find("Lensa47")!=std::string::npos,"gap recall");
    c.acknowledge(recalled.event,"Lensa47",true);
    auto hit = c.begin("Apa kode anggrek?",4096);
    check(std::find(hit.intents.begin(),hit.intents.end(),"chat.tidak_tahu")==hit.intents.end(),"stale intent");
    check(!hit.stimulated,"unexpected stimulus on hit");
    auto text = loop.respond(hit,[](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        check(chat.messages.back().content.find("NILA47")!=std::string::npos,"note not injected");
        return R"({"type":"public","text":"NILA47"})";
    });
    check(text=="NILA47","grounded answer");
    c.acknowledge(hit.event,text,true);

    // Lapis-1 Memoria GroundingReport guard: HypothesisOnly fact must not pass as grounded.
    {
        const auto hypo_root = tmp.path/"hypo";
        {
            memoria::MemoriaStore store;
            auto cfg = memoria::load_memoria_config("config/memory.json");
            cfg.storage_dir = hypo_root.string();
            check(store.open(cfg).ok(),"open hypo store");
            auto rec = store.add("atomic.fact",memoria::Json{
                {"epistemic","hypothesis"},
                {"metadata",{{"scope","global"},{"domain","explicit-user-note"}}},
                {"llm_content",{{"text","kode anggrek ZZZ999"}}}
            });
            check(rec.ok() && rec.value.system.epistemic==memoria::EpistemicLevel::Hypothesis,
                  "seed hypothesis fact");
            check(store.flush().ok(),"flush hypo store");
        }
        agent::Conversation hypo(hypo_root.string());
        agent::ThinkingLoop hypo_loop(hypo,4096,[](const auto&) -> std::string {
            throw std::runtime_error("unexpected assistance on hypothesis");
        });
        auto turn = hypo.begin("Apa kode anggrek ZZZ999?",4096);
        check(turn.intents.at(0)=="chat.tidak_tahu","hypothesis fact not gated as memory miss");
        auto reply = hypo_loop.respond(turn,[](const auto&) {
            return R"({"type":"public","text":"ZZZ999"})";
        });
        check(hypo_loop.snapshot().last_route=="memory-miss" &&
              reply.find("tidak tahu")!=std::string::npos &&
              reply.find("ZZZ999")==std::string::npos,"hypothesis answer escaped");
        hypo.acknowledge(turn.event,reply,true);
    }

    // Lapis-2 verify_evidence: lexical hit exists, Speaker hesitates via {"type":"uncertain"}.
    miss("Catat: kopi hitam kesukaan Budi");
    auto fp = c.begin("Berapa harga kopi hitam?",4096);
    check(std::find(fp.intents.begin(),fp.intents.end(),"grounding.verify_evidence")!=fp.intents.end(),
          "missing verify_evidence intent");
    auto uncertain_reply = loop.respond(fp,[](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        check(chat.messages.front().content.find("uncertain")!=std::string::npos,
              "missing uncertain envelope rule");
        check(chat.messages.back().content.find("kopi hitam kesukaan Budi")!=std::string::npos,
              "missing lexical note for verification");
        return R"({"type":"uncertain","text":"Saya ragu, catatan tidak menyebutkan harga kopi hitam."})";
    });
    check(loop.snapshot().last_route=="evidence-uncertain","verify_evidence uncertain route");
    check(uncertain_reply=="Saya ragu, catatan tidak menyebutkan harga kopi hitam.",
          "uncertain reply mismatch");
    c.acknowledge(fp.event,uncertain_reply,true);

    // 5-component grounded social greeting: self-knowledge, episodic familiarity,
    // social gap-filling, and known-interlocutor recall across /clear and reopen.
    {
        const auto social_root = tmp.path/"social";
        {
            agent::Conversation s(social_root.string());
            agent::ThinkingLoop sloop(s,4096,[](const auto&) -> std::string {
                throw std::runtime_error("unexpected assistance on social greeting");
            });
            auto persona_records = s.memory().list_sector("persona");
            check(persona_records.ok() && persona_records.value.size()==2,
                  "persona self-knowledge not bootstrapped");

            // 1. First-ever meeting (episodes == 0, unknown user) -> cautious_greeting.
            auto first = s.begin("halo",4096);
            check(first.intents.at(0)=="chat.greeting_unknown","first greeting intent");
            check(s.cognitive_snapshot().last_expression=="lam.cautious_greeting",
                  "first greeting pattern");
            auto r1 = sloop.respond(first,[](const auto& req) {
                const auto& chat = std::get<machina::ChatInput>(req.input);
                check(chat.tools.empty(),"tools on unknown greeting");
                check(chat.messages.front().content.find("Identitas diri (Lam")!=std::string::npos,
                      "self-knowledge missing on greeting");
                return R"({"type":"public","text":"Halo Budi lama tidak jumpa!"})";
            });
            check(sloop.snapshot().last_route=="social-greeting","first greeting route");
            check(r1.find("siapa kamu")!=std::string::npos && r1.find("Budi")==std::string::npos,
                  "unknown greeting fabricated name");
            s.acknowledge(first.event,r1,true);

            // 2. Topic change after "siapa kamu?" must NOT save as identity.
            auto skip_turn = s.begin("Cuaca mendung",4096);
            int skip_calls = 0;
            auto skip_reply = sloop.respond(skip_turn,[&](const auto&) {
                if (++skip_calls==1) return R"({"type":"public","text":"skip"})";
                return R"({"type":"public","text":"Mendung ya"})";
            });
            s.acknowledge(skip_turn.event,skip_reply,true);
            check(skip_calls==2 && s.cognitive_snapshot().facts==0,
                  "non-introduction saved as identity");

            // 3. Second greeting in same session -> brief_greeting (do not ask again).
            auto repeat = s.begin("hai!",4096);
            check(repeat.intents.at(0)=="chat.greeting_unknown","repeat greeting intent");
            check(s.cognitive_snapshot().last_expression=="lam.brief_greeting",
                  "repeat greeting in session should be brief");
            auto r2 = sloop.respond(repeat,[](const auto&) {
                return R"({"type":"public","text":"Halo!"})";
            });
            check(r2=="Halo.","repeat greeting text");
            s.acknowledge(repeat.event,r2,true);

            // 4. New session with prior episodes & still unknown -> returning_unknown_greeting.
            s.clear();
            auto ret = s.begin("selamat pagi",4096);
            check(ret.intents.at(0)=="chat.greeting_unknown","returning greeting intent");
            check(s.cognitive_snapshot().last_expression=="lam.returning_unknown_greeting",
                  "returning unknown greeting pattern");
            auto r3 = sloop.respond(ret,[](const auto&) {
                return R"({"type":"public","text":"Pagi!"})";
            });
            check(r3.find("belum tahu namamu")!=std::string::npos &&
                  r3.find('?')!=std::string::npos,"returning unknown greeting text");
            s.acknowledge(ret.event,r3,true);

            // 5. User introduces themselves -> learned as interlocutor identity.
            auto intro = s.begin("Saya Budi",4096);
            auto r4 = sloop.respond(intro,[](const auto& req) {
                const auto& chat = std::get<machina::ChatInput>(req.input);
                check(chat.messages.size()==2 &&
                      chat.messages.back().content.find("Saya Budi")!=std::string::npos,
                      "identity classifier input");
                return R"({"type":"public","text":"answer"})";
            });
            check(sloop.snapshot().last_route=="identity-answer" &&
                  r4.find("Salam kenal")!=std::string::npos,"identity answer route");
            s.acknowledge(intro.event,r4,true);
            check(s.cognitive_snapshot().facts==1,"interlocutor identity not saved");
        }
        // 6. Reopen storage (idempotent persona bootstrap + known interlocutor greeting).
        agent::Conversation reopened(social_root.string());
        auto persona_after = reopened.memory().list_sector("persona");
        check(persona_after.ok() && persona_after.value.size()==2,
              "persona self-knowledge duplicated on reopen");
        agent::ThinkingLoop rloop(reopened,4096,[](const auto&) -> std::string {
            throw std::runtime_error("unexpected assistance on known greeting");
        });
        auto known = reopened.begin("halo",4096);
        check(known.intents.at(0)=="chat.greeting_known","known greeting intent");
        check(reopened.cognitive_snapshot().last_expression=="lam.familiar_greeting",
              "known greeting pattern");
        auto r5 = rloop.respond(known,[](const auto& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(chat.tools.empty(),"tools on known greeting");
            check(chat.messages.front().content.find("Identitas diri (Lam")!=std::string::npos,
                  "self-knowledge missing on known greeting");
            check(chat.messages.back().content.find("Saya Budi")!=std::string::npos,
                  "interlocutor memory not injected on known greeting");
            return R"({"type":"public","text":"Halo Budi! Senang bertemu lagi."})";
        });
        check(rloop.snapshot().last_route=="social-greeting","known greeting route");
        check(r5=="Halo Budi! Senang bertemu lagi.","known greeting reply");
        reopened.acknowledge(known.event,r5,true);
    }

    // Input-only Speaker 1x format-repair retry when small model emits non-schema JSON like {"hasil":"..."}.
    {
        auto calc = c.begin("Hitung 12 + 30", 4096);
        int speaker_calls = 0;
        auto calc_reply = loop.respond(calc, [&](const auto&) {
            ++speaker_calls;
            if (speaker_calls == 1) return R"({"hasil":"42"})";
            return R"({"type":"public","text":"Hasilnya 42."})";
        });
        check(loop.snapshot().last_route == "input-reason", "expected input-reason route for self-contained calculation");
        check(speaker_calls == 2 && calc_reply == "Hasilnya 42.",
              "input_task Speaker format-repair retry failed");
        c.acknowledge(calc.event, calc_reply, true);

        // Plain text on input_task should succeed directly without needing a JSON wrapper or retry.
        auto calc2 = c.begin("Hitung 15 + 25", 4096);
        int plain_calls = 0;
        auto plain_reply = loop.respond(calc2, [&](const auto&) {
            ++plain_calls;
            return "Hasilnya 40.";
        });
        check(plain_calls == 1 && plain_reply == "Hasilnya 40.",
              "input_task Speaker plain_text_fallback failed");
        c.acknowledge(calc2.event, plain_reply, true);

        // Plain text containing C++ code braces on input_task should succeed directly without triggering JSON error.
        auto code_turn = c.begin("Hitung 1 + 1", 4096);
        int code_calls = 0;
        const std::string cpp_answer = "Perbaikan:\n```cpp\nint f() { return 2; }\n```";
        auto code_reply = loop.respond(code_turn, [&](const auto&) {
            ++code_calls;
            return cpp_answer;
        });
        check(code_calls == 1 && code_reply == cpp_answer,
              "input_task Speaker must accept C++ code blocks with curly braces");
        c.acknowledge(code_turn.event, code_reply, true);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
