#include "thinking.hpp"
#include "spontaneous.hpp"
#include "machina/machina.hpp"
#include <filesystem>
#include <iostream>
#include <unistd.h>

using namespace simulacrum;
using namespace agent;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace v = consilium::voluntas;
using memoria::Json;

void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}
struct Temp {
    fs::path dir = fs::temp_directory_path()/("sim-m5-"+std::to_string(getpid()));
    Temp(){ check(fs::create_directory(dir),"temp"); }
    ~Temp(){ std::error_code ec; fs::remove_all(dir,ec); }
};

template<class F> void wait_for(F ready, const std::string& label) {
    for (int i=0;i<1000;++i) {
        if (ready()) return;
        std::this_thread::sleep_for(3ms);
    }
    throw std::runtime_error("timeout: "+label);
}

void note(Conversation& c, const std::string& text) {
    auto turn=c.begin("Catat: "+text,4096);
    c.acknowledge(turn.event,"Baik.",true);
}

auto tasks(const fs::path& root) {
    v::SqliteAgendaStore db;
    check(db.open((root/"voluntas/agenda.sqlite").string()),"open");
    v::AgendaFilter f;
    f.open_only=false;
    f.session_id="lam-thinking";
    return db.list(f);
}

const std::string focus=R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":2,"topic":"Kebun pintar"}}</tool_call>)";
const std::string report=R"(<tool_call>{"name":"report_result","arguments":{"association":"Sensor untuk anggrek","shift":"Pengairan","desire":"Pelajari sensor","communication":"Tanyakan kebutuhan air"}}</tool_call>)";

ThinkingLoop::Clocks quiet() {
    return {{},{},[t=int64_t{0}]() mutable {auto old=t; t+=60000; return old;}};
}

void policy_test() {
    using namespace consilium::behavior::detail;
    persona::PersonaState p{};
    auto decide=[&](size_t n){return choose(p,n,60000,false,false);};
    check(decide(0)==Activity::Rest && decide(1)==Activity::Remember &&
          decide(2)==Activity::Explore,"baseline");
    check(choose(p,2,59999,false,false)==Activity::Rest &&
          choose(p,2,60000,true,false)==Activity::Rest &&
          choose(p,2,60000,false,true)==Activity::Rest,"resource gates");
    p.emotion.positive.intensity=0.4;
    check(decide(2)==Activity::Daydream,"positive");
    p.emotion.vigilance=0.8;
    check(decide(2)==Activity::Rest,"vigilance");
    p.emotion.vigilance=0;
    p.emotion.negative.intensity=0.8;
    check(decide(2)==Activity::Rest,"distress");
    Json cp={{"activity","daydream"},{"focus","Kebun pintar"},{"results",{"chosen"}}};
    spontaneous::accept(cp,report);
    check(cp.at("report").at("kind")=="imagination","imagination");
    auto reject=[&](Json state,const std::string& raw) {
        bool rejected=false;
        try { spontaneous::accept(state,raw); }
        catch (const std::runtime_error&) { rejected=true; }
        check(rejected,"invalid call accepted");
    };
    reject(cp,R"(<tool_call>{"name":"report_result","arguments":{"association":"Kebun pintar"}}</tool_call>)");
    reject(cp,R"(<tool_call>{"name":"report_result","arguments":{"association":"A","write":"B"}}</tool_call>)");
    reject(cp,focus);
    Json pending={{"activity","explore"},{"goal","Jelajahi"},{"results",Json::array()},
                  {"candidates",Json::array({{{"id","one"},{"version",1}}})}};
    reject(pending,R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":0,"topic":"explore"}}</tool_call>)");
    reject(pending,R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":1,"topic":"Ulang"}}</tool_call>)");
    reject(pending,report);
}

void seed(Conversation& c) {
    note(c,"Saya merawat anggrek di kebun.");
    note(c,"Saya membuat sensor kelembapan tanah.");
    c.clear();
}

void live_test(const fs::path& dir) {
    Conversation c(dir.string());
    seed(c);
    machina::Machina engine;
    engine.configure(machina::ConfigSource<machina::MachinaConfig>(machina::load_machina_config(c.runtime())));
    auto model=machina::load_model_config("config/llm.machina.json");
    auto start=std::chrono::steady_clock::now();
    {
        ThinkingLoop loop(c,4096,[&](const auto& req){
            auto result=engine.generate(machina::ConfigSource<machina::ModelConfig>(model),req);
            check(result.ok(),result.error_message);
            auto text=result.value.as_text();
            check(text && (result.value.finish_reason==machina::FinishReason::EOG ||
                  result.value.finish_reason==machina::FinishReason::StopString),"incomplete generation");
            std::cout<<"Qwen synthetic fixture: "<<text->text<<std::endl;
            return text->text;
        },quiet());
        while (loop.status().find("completed 2/2")==std::string::npos) {
            check(loop.status().find("cancelled")==std::string::npos &&
                  std::chrono::steady_clock::now()-start<400s,loop.status());
            std::this_thread::sleep_for(100ms);
        }
    }
    auto items=tasks(dir);
    check(items.size()==1,"one activity");
    auto cp=Json::parse(items.front().payload);
    std::cout<<"PASS live "<<cp.at("activity")<<" sources="<<cp.at("refs").size()
             <<" elapsed_ms="<<std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now()-start).count()<<std::endl;
}

int main(int argc,char** argv) try {
    Temp tmp;
    if (argc==2 && std::string(argv[1])=="--live") { live_test(tmp.dir); return 0; }
    policy_test();
    {
        auto root=tmp.dir/"one";
        Conversation c(root.string());
        note(c,"Saya menyukai kebun.");
        std::atomic<int> generated{0};
        {
            ThinkingLoop loop(c,4096,[&](const auto&)->std::string {
                if (++generated==1) return R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":0,"topic":"Taman"}}</tool_call>)";
                return report;
            },quiet());
            wait_for([&]{return loop.status().find("completed 2/2")!=std::string::npos;},"remember");
        }
        auto rows=tasks(root);
        check(generated==2 && rows.size()==1 && Json::parse(rows[0].payload).at("activity")=="remember","one source");
    }
    {
        auto root=tmp.dir/"many";
        Conversation c(root.string());
        for (int i=0;i<5;++i) {
            note(c,"Kebun nomor "+std::to_string(i)+" "+std::string(900,'x'));
            std::this_thread::sleep_for(3ms);
        }
        std::atomic<int> generated{0};
        {
            ThinkingLoop loop(c,4096,[&](const auto& req)->std::string {
                const auto& prompt=std::get<machina::ChatInput>(req.input).messages.back().content;
                if (++generated==1) {
                    check(prompt.find("nomor 0")==std::string::npos && prompt.find("nomor 1")!=std::string::npos,
                          "latest four");
                    return focus;
                }
                check(prompt.find("nomor 1")==std::string::npos && prompt.find("nomor 2")==std::string::npos &&
                      prompt.find("nomor 3")!=std::string::npos && prompt.find("nomor 4")!=std::string::npos,
                      "selected subset");
                return report;
            },quiet());
            wait_for([&]{return loop.status().find("completed 2/2")!=std::string::npos;},"four candidates");
        }
        auto rows=tasks(root);
        check(generated==2 && rows.size()==1 && Json::parse(rows[0].payload).at("candidates").size()==4,"cap");
    }
    std::atomic<int> calls{0};
    {
        Conversation c(tmp.dir.string());
        seed(c);
        ThinkingLoop loop(c,4096,[&](const auto& req)->std::string{
            auto chat=std::get<machina::ChatInput>(req.input);
            const auto& prompt=chat.messages.back().content;
            check(prompt.find("anggrek")!=std::string::npos &&
                  prompt.find("sensor")!=std::string::npos,"two notes");
            if (++calls==1) return focus;
            check(prompt.find("Kebun pintar")!=std::string::npos,"focus lost");
            wait_for([&]{return req.abort_signal->load();},"interrupt");
            return "FRAGMEN";
        },quiet());
        wait_for([&]{return calls==2;},"association");
        {
            ThinkingLoop::SpeakerSlot slot(loop);
            auto turn=c.begin("halo",4096);
            for (const auto& m:turn.speaker.messages)
                check(m.content.find("Kebun pintar")==std::string::npos,"private focus");
            c.acknowledge(turn.event,"Halo!",true);
            check(loop.status().find("active 1/2")!=std::string::npos,"checkpoint");
        }
        wait_for([&]{return calls==3;},"resume after Speaker");
    }
    auto initial=tasks(tmp.dir);
    check(initial.size()==1 && initial[0].topic_id=="Kebun pintar" &&
          initial[0].payload.find("FRAGMEN")==std::string::npos,"interrupted focus");
    {
        Conversation c(tmp.dir.string());
        ThinkingLoop loop(c,4096,[&](const auto& req) {
            const auto& chat=std::get<machina::ChatInput>(req.input);
            check(chat.tools.at(0).name=="report_result" &&
                  chat.messages.back().content.find("Kebun pintar")!=std::string::npos,"recovery");
            ++calls;
            return report;
        },quiet());
        wait_for([&]{return loop.status().find("completed 2/2")!=std::string::npos;},"restart");
        auto counts=c.memory().stats().count_by_sector;
        check(counts["fact"]==2 && counts["episode"]==3,
              "unexpected counts "+std::to_string(counts["fact"])+" facts, "+
              std::to_string(counts["episode"])+" episodes");
    }
    {
        Conversation c(tmp.dir.string());
        ThinkingLoop loop(c,4096,[&](const auto&){++calls; return focus;},quiet());
        std::this_thread::sleep_for(80ms);
    }
    auto finished=tasks(tmp.dir);
    check(calls==4 && finished.size()==1,"repeated evidence");
    const auto cp=Json::parse(finished[0].payload);
    check(cp.at("refs").size()==2 && cp.at("report").at("kind")=="inference" &&
          cp.at("proposals").size()==3 && cp.at("communication_allowed")==false,"report");
    {
        Conversation c(tmp.dir.string());
        note(c,"Saya menanam mawar.");
        ThinkingLoop loop(c,4096,[&](const auto&){++calls;return std::string(
            R"(<tool_call>{"name":"choose_focus","arguments":{"first":4,"second":1,"topic":"X"}}</tool_call>)");},quiet());
        wait_for([&]{return loop.status().find("cancelled")!=std::string::npos;},"invalid focus");
    }
    check(calls==5 && tasks(tmp.dir).size()==2,"new evidence");
    std::cout<<"PASS M5"<<std::endl;
} catch(const std::exception& e) {std::cerr<<e.what()<<std::endl; return 1;}
