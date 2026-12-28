#include "thinking.hpp"
#include <filesystem>
#include <iostream>
#include <sys/wait.h>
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
    fs::path dir = fs::temp_directory_path()/("sim-m3-"+std::to_string(getpid()));
    Temp(){ check(fs::create_directory(dir),"temp"); }
    ~Temp(){ std::error_code ec; fs::remove_all(dir,ec); }
};
constexpr int64_t start = 1700000000000;
ThinkingLoop::Clocks clocks(int64_t wall) {
    return {[wall]{return wall;}, [t=int64_t{0}]() mutable {return t+=10;}};
}
template<class F> void wait_for(F done) {
    for(int i=0;i<1000;++i) {
        if(done()) return;
        std::this_thread::sleep_for(3ms);
    }
    throw std::runtime_error("timeout");
}
void interrupt(const fs::path& root, bool crash) {
    Conversation c(root.string());
    auto note=c.begin("Catat: anggrek NILA47",4096);
    c.acknowledge(note.event,"OK",true);
    std::atomic<int> calls{0};
    ThinkingLoop loop(c,4096,[&](const auto& req)->std::string {
        if (++calls==1) return "first-result";
        if (crash) kill(getpid(),SIGKILL);
        wait_for([&]{return req.abort_signal->load();});
        return "discard";
    },clocks(start));
    loop.schedule("anggrek");
    wait_for([&]{return calls==2;});
}
Json payload(const fs::path& root, std::string edit="") {
    v::SqliteAgendaStore db;
    check(db.open((root/"voluntas/agenda.sqlite").string()),"open agenda");
    v::AgendaFilter f;
    f.session_id="lam-thinking";
    f.open_only=false;
    auto rows=db.list(f);
    check(rows.size()==1 && rows.front().horizon==v::GoalHorizon::Session,"session isolation");
    auto item=rows.front();
    auto cp=Json::parse(item.payload);
    if(!edit.empty()){
        if(edit=="profile") cp["persona"]["profile"]="other";
        if(edit=="emotion") cp["affect"]["vigilance"]=0.99;
        item.payload=cp.dump();
        item.paused=true;
        check(db.update(item),"edit");
    }
    return cp;
}
void scenario(const fs::path& root, std::string mode) {
    bool crash=mode=="crash";
    if(crash) {
        auto pid=fork();
        check(pid>=0,"fork");
        if(!pid) {
            try { interrupt(root,true); } catch(...) {}
            _exit(2);
        }
        int status=0;
        check(waitpid(pid,&status,0)==pid && WIFSIGNALED(status) && WTERMSIG(status)==SIGKILL,"SIGKILL");
    } else interrupt(root,false);
    auto before=payload(root,mode=="emotion" || mode=="profile" ? mode : "");
    check(before.at("refs").size()==1 && before.at("operations").size()==1,"checkpoint");
    if(mode=="missing" || mode=="changed") {
        memoria::MemoriaStore store;
        auto cfg=memoria::load_memoria_config("config/memory.json");
        cfg.storage_dir=root.string();
        check(store.open(cfg).ok(),"open memory");
        auto id=before.at("refs").begin().key();
        if(mode=="missing") check(store.remove(id).ok(),"remove");
        else {
            auto record=store.get(id).value;
            record.llm_content["text"]="anggrek baru";
            check(store.overwrite(id,Json{{"metadata",record.metadata},{"llm_content",record.llm_content}}).ok(),"overwrite");
        }
        check(store.flush().ok(),"flush");
    }
    int64_t now=start+3600000;
    std::string reason;
    if(mode=="expired"){now=start+86400000; reason="expired";}
    if(mode=="rollback"){now=start-3600000; reason="clock_rollback";}
    if(mode=="missing") reason="missing_evidence";
    if(mode=="changed") reason="changed_evidence";
    if(mode=="profile") reason="profile_changed";
    std::atomic<int> calls{0};
    for(int i=0;i<2;++i) {
        Conversation c(root.string());
        check(c.memory().stats().count_by_sector["episode"]==1,"offline experience");
        ThinkingLoop loop(c,4096,[&](const auto& req){
            ++calls;
            auto text=std::get<machina::ChatInput>(req.input).messages.back().content;
            check(text.find("first-result")!=std::string::npos && text.find("NILA47")!=std::string::npos,"restore");
            return "final-result";
        },clocks(now));
        if(reason.empty()) {
            wait_for([&]{return loop.status().find("completed 2/2")!=std::string::npos;});
            if(mode=="emotion") check(loop.status().find("recontextualize")!=std::string::npos,"emotion");
        } else check(loop.status().find(reason)!=std::string::npos,mode+" "+loop.status());
    }
    auto after=payload(root);
    check(calls==(reason.empty()?1:0),"replay "+mode);
    check(after.at("active_ms").get<int64_t>()==before.at("active_ms").get<int64_t>()+(reason.empty()?10:0),"offline time");
    if(crash) check(before.at("in_flight")==after.at("operations").at(1),"operation id");
    std::cout<<"PASS "<<mode<<std::endl;
}
void priority(const fs::path& root) {
    {
        Conversation c(root.string());
        bool locked=false;
        try { Conversation other(root.string()); }
        catch (const std::runtime_error& e) {
            locked=std::string(e.what()).find("Cannot lock agent storage")!=std::string::npos;
        }
        check(locked,"duplicate worker");
        ThinkingLoop loop(c,4096,[](const auto&){return "unexpected";},clocks(start));
        loop.schedule("normal",false,30s);
        loop.schedule("urgent",true,30s);
    }
    std::vector<std::string> prompts;
    {
        Conversation c(root.string());
        ThinkingLoop loop(c,4096,[&](const auto& req){
            prompts.push_back(std::get<machina::ChatInput>(req.input).messages.back().content);
            return "done";
        },clocks(start+60000));
        wait_for([&]{return loop.status().find("#1 completed 2/2")!=std::string::npos;});
    }
    check(prompts.size()==4 && prompts.front().find("focus: urgent")!=std::string::npos,
          "recovered priority");
    std::cout<<"PASS priority + storage lock\n";
}

int main() try {
    Temp tmp;
    priority(tmp.dir/"priority");
    for(auto mode:{"normal","crash","expired","rollback","missing","changed","profile","emotion"})
        scenario(tmp.dir/mode,mode);
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
