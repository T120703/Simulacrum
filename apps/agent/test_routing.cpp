#include "thinking.hpp"
#include <filesystem>
#include <iostream>
#include <fstream>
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
    fs::path dir = fs::temp_directory_path()/("sim-m4-"+std::to_string(getpid()));
    Temp(){ check(fs::create_directory(dir),"temp"); }
    ~Temp(){ std::error_code ec; fs::remove_all(dir,ec); }
};

int main() try {
    Temp tmp;
    Conversation c(tmp.dir.string());
    std::ifstream data("apps/agent/m0/run2-dual.jsonl");
    std::string line,request,answer;
    while (std::getline(data,line)) {
        auto item=Json::parse(line);
        if (item["case"]=="tool") request=item.at("stream");
        if (item["case"]=="envelope") answer=item.at("stream");
    }
    check(!request.empty() && !answer.empty(),"M0 fixtures");
    const std::string recall=R"(<tool_call>{"name":"recall","arguments":{"query":"anggrek"}}</tool_call>)";
    const std::string report=R"(<tool_call>{"name":"report_result","arguments":{"text":"simpulan privat"}}</tool_call>)";
    const std::string reason="bandingkan dua usulan ini dan pilih satu";
    auto seed=c.begin("Catat: kode anggrek NILA47",4096);
    c.acknowledge(seed.event,"Baik",true);
    std::atomic<int64_t> clock{0};
    ThinkingLoop::Generate generate;
    // Open the inspection connection before the worker starts using SQLite.
    v::SqliteAgendaStore db;
    check(db.open((tmp.dir/"voluntas/agenda.sqlite").string()),"open");
    v::AgendaFilter f;
    f.session_id="lam-assist";
    f.open_only=false;
    ThinkingLoop loop(c,4096,[&](const auto& req){return generate(req);},
                      {{},[&]{return clock.load();}});
    auto direct=c.begin("halo",4096);
    check(loop.respond(direct,[&](const auto&){return answer;})=="Empat","direct");
    c.acknowledge(direct.event,"Empat",true);
    check(db.list(f).empty(),"direct scheduled task");
    for (std::string mode:{"intent","speaker","both","plan"}) {
        auto turn=c.begin(mode=="speaker"?"halo":mode=="plan"?"pecah tugas ini menjadi beberapa langkah":reason,4096);
        auto count=db.list(f).size();
        int calls=0,passes=0;
        bool found=false,seen=false;
        generate=[&](const auto& req) {
            const auto& chat=std::get<machina::ChatInput>(req.input);
            if (++calls==1) return recall;
            found=chat.messages.back().content.find("NILA47")!=std::string::npos;
            return report;
        };
        auto text=loop.respond(turn,[&](const auto& req) {
            const auto& chat=std::get<machina::ChatInput>(req.input);
            seen=chat.messages.front().content.find("simpulan privat")!=std::string::npos;
            if (++passes==1 && mode!="intent" && mode!="plan") return request;
            return answer;
        });
        check(text=="Empat" && calls==2 && found && seen && db.list(f).size()==count+1,mode);
        c.acknowledge(turn.event,text,true);
        std::cout<<"PASS "<<mode<<std::endl;
    }
    for (std::string mode:{"bad","forbidden","timeout","interrupt","stale","limit","duplicate","leak","unknown"}) {
        auto turn=c.begin(reason,4096);
        int calls=0;
        bool aborted=false;
        auto cancel=std::make_shared<std::atomic<bool>>(false);
        generate=[&](const auto& req)->std::string {
            ++calls;
            if (mode=="bad") return "<tool_call>{";
            if (mode=="forbidden") return R"(<tool_call>{"name":"write","arguments":{"text":"x"}}</tool_call>)";
            if (mode=="limit") return recall;
            if (mode=="timeout") clock+=60000;
            if (mode=="interrupt") cancel->store(true);
            if (mode=="timeout" || mode=="interrupt") {
                for (int i=0;i<100 && !req.abort_signal->load();++i) std::this_thread::sleep_for(2ms);
                aborted=req.abort_signal->load();
            }
            if (mode=="stale") c.acknowledge(turn.event,"",false);
            return report;
        };
        bool rejected=false;
        try {
            auto text=loop.respond(turn,[&](const auto&)->std::string {
                if (mode=="duplicate") return R"({"type":"public","text":"x","text":"y"})";
                if (mode=="leak") return answer+request;
                if (mode=="unknown") return report;
                return answer;
            },cancel);
            rejected=text.empty();
        } catch (const std::runtime_error&) {rejected=true;}
        if (mode=="interrupt" || mode=="timeout") check(aborted,"missing abort signal");
        check(rejected && calls==(mode=="limit"?3:1),mode);
        c.acknowledge(turn.event,"",false);
        std::cout<<"PASS "<<mode<<std::endl;
    }
    auto stale=c.begin(reason,4096);
    c.acknowledge(stale.event,"",false);
    c.clear();
    auto fresh=c.begin(reason,4096);
    bool rejected=false;
    try { loop.respond(stale,[&](const auto&){return answer;}); }
    catch (const std::runtime_error&) {rejected=true;}
    check(rejected,"old session");
    auto changed=fresh;
    ++changed.revision;
    rejected=false;
    try { loop.respond(changed,[&](const auto&){return answer;}); }
    catch (const std::runtime_error&) {rejected=true;}
    check(rejected,"stale revision");
    c.acknowledge(fresh.event,"",false);
    f.open_only=true;
    check(db.list(f).empty(),"orphan");
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
