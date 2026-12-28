#include "thinking.hpp"
#include "drives.hpp"
#include <filesystem>
#include <iostream>
#include <cmath>
#include <unistd.h>

using namespace simulacrum;
using namespace agent;
using namespace consilium::behavior::detail;
using namespace std::chrono_literals;
namespace fs=std::filesystem;

void check(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}
struct Temp {
    fs::path root=fs::temp_directory_path()/("sim-m6-agent-"+std::to_string(getpid()));
    Temp(){ check(fs::create_directory(root),"temp"); }
    ~Temp(){std::error_code ec; fs::remove_all(root,ec);}
};

void note(Conversation& c, const std::string& value) {
    auto t=c.begin("Catat: "+value,4096);
    c.acknowledge(t.event,"Baik.",true);
    c.acknowledge(t.event,"Baik.",true);
}

ThinkingLoop::Clocks quiet() {
    return {{},{},[t=int64_t{0}]() mutable {auto old=t; t+=60000; return old;}};
}

int main() try {
    Temp tmp;
    const auto root=tmp.root.string();
    const auto file=(tmp.root/"behavior/drives.sqlite").string();
    persona::PersonaState p{};
    p.personality.traits={{"curiosity",.95},{"warmth",.85}};
    auto state=[&] {return Motivation(file,p).evaluate();};
    auto near=[](double x,double y){return std::abs(x-y)<.001;};
    {
        Conversation c(root);
        auto cancelled=c.begin("Catat: lewati",4096);
        c.acknowledge(cancelled.event,"Sebagian",false);
        ThinkingLoop loop(c,4096,[](const auto& req) {
            const auto& chat=std::get<machina::ChatInput>(req.input);
            if (chat.messages.back().content.find("tidakada")==std::string::npos)
                return R"(<tool_call>{"name":"recall","arguments":{"query":"tidakada"}}</tool_call>)";
            return R"(<tool_call>{"name":"report_result","arguments":{"text":"Kosong"}}</tool_call>)";
        });
        auto t=c.begin("bandingkan dua usulan ini dan pilih satu",4096);
        auto answer=loop.respond(t,[](const auto&){return R"({"type":"public","text":"Belum tersedia."})";});
        check(answer=="Belum tersedia.","assistance");
        c.acknowledge(t.event,"",false);
    }
    auto before=state();
    check(near(before.social,.85) && near(before.curiosity,.95),"partial or empty recall credited");
    {
        Conversation c(root);
        note(c,"Anggrek di kebun");
        note(c,"Sensor tanah");
        c.clear();
    }
    auto seeded=state();
    check(near(seeded.social,.55) && near(seeded.curiosity,1),"note or episode attribution");
    std::atomic<int> calls{0};
    {
        Conversation c(root);
        ThinkingLoop loop(c,4096,[&](const auto&){
            std::this_thread::sleep_for(15ms);
            if (++calls==1) return R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":2,"topic":"Kebun otomatis"}}</tool_call>)";
            return R"(<tool_call>{"name":"report_result","arguments":{"association":"Sensor dapat mengatur pengairan."}}</tool_call>)";
        },quiet());
        for (int i=0;i<1000 && loop.status().find("completed 2/2")==std::string::npos;++i)
            std::this_thread::sleep_for(3ms);
        check(loop.status().find("completed 2/2")!=std::string::npos,"exploration");
    }
    auto completed=state();
    check(near(completed.curiosity,.8) && near(completed.social,.55) && completed.rest>seeded.rest,
          "verified report and active time");
    {
        Conversation c(root);
        ThinkingLoop loop(c,4096,[&](const auto&){++calls;return "";},quiet());
    }
    check(near(state().curiosity,.8) && calls==2,"duplicate recovery");
    {
        Conversation c(root);
        note(c,"Catatan ketiga");
    }
    {
        DriveTime now{0,0};
        Motivation m(file,p,[&]{return now;});
        m.thinking(true);
        now.mono_ms=7200000;
        m.thinking(false);
        check(m.evaluate().postpone(),"fatigue");
    }
    {
        Conversation c(root);
        std::atomic<int> polls{0};
        ThinkingLoop loop(c,4096,[&](const auto&){++calls;return "";},
                          {{},{},[&]{return 60000LL*polls++;}});
        for(int i=0;i<500 && polls<2;++i) std::this_thread::sleep_for(2ms);
        check(polls>=2 && loop.status().find("cancelled")==std::string::npos,"idle check");
    }
    check(calls==2,"fatigue bypass");
    std::cout<<"PASS conversation, recall, fulfillment, recovery, fatigue\n";
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
