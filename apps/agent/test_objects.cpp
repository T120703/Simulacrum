#include "thinking.hpp"
#include "objects.hpp"
#include <filesystem>
#include <iostream>
#include <unistd.h>

using namespace simulacrum;
using namespace agent;
using namespace consilium::behavior::detail;
using namespace std::chrono_literals;
using memoria::Json;
namespace fs=std::filesystem;
namespace v=consilium::voluntas;

void check(bool ok,const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temp {
    fs::path root=fs::temp_directory_path()/("sim-m7-"+std::to_string(getpid()));
    Temp(){check(fs::create_directory(root),"create test directory");}
    ~Temp(){std::error_code ec;fs::remove_all(root,ec);}
};

void note(Conversation& c,const std::string& text) {
    auto turn=c.begin("Catat: "+text,4096);
    c.acknowledge(turn.event,"Baik.",true);
}

std::vector<v::AgendaItem> tasks(const fs::path& root) {
    v::SqliteAgendaStore db;
    check(db.open((root/"voluntas/agenda.sqlite").string()),"read Voluntas");
    v::AgendaFilter f;
    f.open_only=false;
    f.session_id="lam-thinking";
    return db.list(f);
}

persona::PersonaState profile() {
    persona::PersonaState p{};
    p.personality.traits={{"curiosity",.95},{"warmth",.85}};
    return p;
}
Object source(int n,const std::string& text,bool complete=true) {
    memoria::MemoryRecord f;
    f.system.memory_id="m"+std::to_string(n);
    f.system.created_at=n;
    f.system.template_id="atomic.fact";
    f.metadata["domain"]="explicit-user-note";
    f.llm_content["text"]=text;
    return Objects::project(f,complete).value();
}

void simulate() {
    auto p=profile();
    DriveTime clock{1000,0};
    Motivation m(":memory:",p,[&]{return clock;});
    auto a=source(1,"[A] Apakah sudah tumbuh?");
    auto b=source(2,"Benih lain",false);
    auto dup=source(3,"  BENIH   lain ",false);
    check(b.id==dup.id,"normalize");
    m.refresh({a,b,dup},{});
    auto r=m.objects();
    check(r.rows.size()==2 && r.rank({1,.1,0}).front().id==a.id,"salience");
    check(r.rank({.2,1,0}).front().id==b.id,"social affinity");
    check(hybrid(p,{},Drives{1,1,0},60000,false,false)==Activity::Rest,"no object");
    check(hybrid(p,{a},Drives{1,1,0},60000,false,false)==Activity::Explore,"question");
    check(hybrid(p,{a},Drives{1,1,.8},60000,false,false)==Activity::Rest,"rest");
    auto edited=a;
    edited.version++;
    m.refresh({edited},{});
    auto blocked=m.objects();
    check(blocked.rows.at(a.id).blocked && blocked.rows.at(b.id).blocked &&
          blocked.rank({1,1,0}).empty(),"deleted and changed references");
    auto fresh=source(4,"[a] Bukti segar");
    m.refresh({edited,fresh},{});
    check(!m.objects().rows.at(a.id).blocked && m.objects().rows.size()==2,"reactivate");
    clock.wall_ms=4+Objects::lifetime;
    m.refresh({fresh},{});
    check(m.objects().rank({1,1,0}).empty(),"dormant 24h");
    clock.wall_ms=10;
    check(m.objects().rank({1,1,0}).empty(),"rollback");

    std::vector<Object> many;
    for (int i=1;i<=256;++i) many.push_back(source(i,"catatan-"+std::to_string(i)));
    Motivation cap(":memory:",p,[&]{return clock;});
    cap.refresh(many,{});
    clock.wall_ms=1000+Objects::lifetime;
    auto next=source(257,"baru");
    next.created=clock.wall_ms;
    many.push_back(next);
    cap.refresh(many,{many.front().id});
    auto limited=cap.objects();
    check(limited.rows.size()==256 && limited.rows.count(many.front().id) &&
          !limited.rows.count(many[1].id) && limited.rows.count(next.id),"retention and pin");
    cap.refresh(many,{});
    check(!cap.objects().rows.count(many[1].id),"evicted source reappeared");
    std::cout<<"PASS rank, revalidation, dormancy and retention\n";
}

Objects read(const fs::path& root) {
    return Motivation((root/"behavior/drives.sqlite").string(),profile()).objects();
}

void run(const fs::path& root,bool combine,bool propose=false,bool expect_desire=false) {
    Conversation c(root.string());
    std::atomic<int> count{0};
    std::atomic<bool> found{false};
    ThinkingLoop loop(c,4096,[&](const auto& req)->std::string {
        const auto& chat=std::get<machina::ChatInput>(req.input);
        if (++count==1) {
            found=chat.messages.back().content.find("Telusuri pengairan")!=std::string::npos;
            return combine ?
                R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":2,"topic":"Kebun cerdas"}}</tool_call>)" :
                R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":0,"topic":"Bibit anggrek"}}</tool_call>)";
        }
        return propose ?
            R"(<tool_call>{"name":"report_result","arguments":{"association":"Hubungan sensor dan air","desire":"Telusuri pengairan"}}</tool_call>)" :
            R"(<tool_call>{"name":"report_result","arguments":{"association":"Bibit memerlukan air."}}</tool_call>)";
    },{{},{},[t=int64_t{0}]() mutable {auto was=t; t+=60000;return was;}});
    for(int i=0;i<1500 && count<2;++i) std::this_thread::sleep_for(2ms);
    check(count==2,"two inferences");
    check(found==expect_desire,"private proposal provenance");
    for(int i=0;i<1000 && loop.status().find("active")!=std::string::npos;++i)
        std::this_thread::sleep_for(2ms);
}

int main() try {
    simulate();
    Temp tmp;
    const auto root=tmp.root;
    const auto a=source(1,"[anggrek] x").id, b=source(2,"[sensor] y").id;
    {
        Conversation c(root.string());
        note(c,"[anggrek] Bagaimana menanam bibit?");
        note(c,"[sensor] Sensor kelembapan");
    }
    auto init=read(root);
    check(init.rows.size()==2 && init.rows.at(a).question && init.rows.at(b).fulfilled.at("social")==1,
          "episode credit");
    check(Json(init).dump().find("anggrek")==std::string::npos,"copied note");
    run(root,false);
    auto one=read(root);
    check(one.rows.at(a).closed() && !one.rows.at(b).closed() && one.rows.at(b).activity==0,
          "A closed B");
    check(one.rows.at(a).habituation==.5 && one.rank({1,1,0}).front().id==b,"local fulfillment");
    {
        Conversation c(root.string());
        note(c,"[ANGGREK] Benih baru perlu air?");
    }
    auto reopened=read(root);
    check(reopened.rows.size()==2 && !reopened.rows.at(a).closed() &&
          reopened.rows.at(a).habituation==0,"new evidence");
    run(root,true,true);
    auto two=read(root);
    check(two.rows.at(a).peer==b && two.rows.at(b).peer==a &&
          two.rows.at(a).desire>0 && two.rows.at(b).fulfilled.at("curiosity")==1,"association");
    check(Json(two).dump().find("Telusuri")==std::string::npos,"copied proposal");
    {
        Conversation c(root.string());
        note(c,"Tanah kebun");
    }
    run(root,false,false,true);
    check(tasks(root).size()==3,"duplicate or missing activity");
    std::cout<<"PASS independent objects, stable identity, combination, private desire and replay\n";
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
