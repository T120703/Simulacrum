#include "conversation.hpp"
#include <iostream>
#include <algorithm>
#include <fstream>

using namespace simulacrum;
using namespace agent;
namespace fs = std::filesystem;

static void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
struct Temp {
    fs::path dir = fs::temp_directory_path() /
        ("agent-m1-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { check(fs::create_directory(dir), "temp directory"); }
    ~Temp() { std::error_code ec; fs::remove_all(dir,ec); }
};
static auto records(Conversation& a, const std::string& sector) {
    auto list = a.memory().list_sector(sector);
    check(list.ok(),list.error_message);
    return list.value;
}
static bool contains(const Turn& turn, const std::string& text) {
    for (const auto& msg : turn.speaker.messages)
        if (msg.content.find(text)!=std::string::npos) return true;
    return false;
}
static void check_migration() {
    using Json = memoria::Json;
    auto defs = consilium::intentio::parse_pipeline_definitions(
        Json::parse(std::ifstream("config/agent-m1/intents.json")).dump());
    consilium::intentio::IntentPipeline pipeline(defs);
    for (std::string name : {"lam","tool"}) {
        auto old = Json::parse(std::ifstream("config/intents."+name+".v5.json"));
        for (const auto& original : old.at("phase_1_classify").at("intents")) {
            const std::string key = original.at("key");
            auto record = std::find_if(defs.records.begin(),defs.records.end(),
                [&](const auto& r){ return r.key==key && r.pack_id==name; });
            check(record!=defs.records.end() && original.at("examples")==record->examples,
                  "missing examples "+key);
            consilium::intentio::IntentQuery query;
            query.state.set("has_workspace",true);
            query.state.set("memory_enabled",true);
            query.state.set("origin_tier","tier1");
            for (const auto& example : record->examples) {
                query.text = example;
                auto result = pipeline.process(query);
                const auto& active = result.intent.active_names;
                check(result.ok() && std::find(active.begin(),active.end(),key)!=active.end(),
                      "recognition "+key+" for "+example);
            }
        }
    }
    auto env = machina::load_machina_config("config/agent-m1/runtime.json");
    check(env.session.default_session_id=="agent-main" &&
          env.session_cache_path==".cache/llamaseed/session-cache","legacy runtime mapping");
}
int main() try {
    check_migration();
    Temp tmp;
    size_t catalog;
    {
        Conversation agent(tmp.dir.string());
        auto env = machina::load_machina_config(agent.runtime());
        check(env.execution_mode==machina::ExecutionMode::Sequential && env.max_concurrency==1 &&
              env.session.default_session_id=="lam-chat","runtime mapping");
        catalog = records(agent,"behavior").size();
        check(catalog>0,"catalog empty");
        auto greeting = agent.begin("halo",4096);
        check(greeting.stimulated && greeting.intents.at(0)=="chat.chitchat","greeting stimulus");
        check(greeting.thinking.profile=="thinking" && !contains(greeting,"chat.chitchat") &&
              !contains(greeting,"Respond to user"),"private context leaked");
        bool refused = false;
        try { agent.begin("halo",4096); } catch (const std::logic_error&) { refused=true; }
        check(refused,"duplicate begin");
        agent.acknowledge(greeting.event,"Halo juga!",true);
        agent.acknowledge(greeting.event,"Halo juga!",true);
        check(agent.delivered()==behavior::Phase::Closing,"closing");
        auto second = agent.begin("ingat bahwa kode batal ZULU",4096);
        check(contains(second,"Halo juga!"),"history");
        agent.acknowledge(greeting.event,"stale",true);
        agent.acknowledge(second.event,"",false);
        check(!agent.delivered(),"cancelled before delivery");
        for (auto text : {"Baik", "Baik. Saya"}) {
            auto t = agent.begin("catat: kode parsial ZULU",4096);
            agent.acknowledge(t.event,text,false);
            agent.acknowledge(t.event,text,true);
            check(agent.delivered()==(std::string(text)=="Baik" ? behavior::Phase::Opening :
                  behavior::Phase::Main),"partial phase");
        }
        check(agent.memory().stats().count_by_sector["episode"]==1 && records(agent,"fact").empty(),"partial persisted");
        auto note = agent.begin("Ingat bahwa saya menyukai warna nila safir",4096);
        agent.acknowledge(note.event,"Baik.",true);
        agent.acknowledge(note.event,"Baik.",true);
        auto facts = records(agent,"fact");
        auto episodes = agent.memory().stats().count_by_sector["episode"];
        check(episodes==2 && facts.size()==1,"duplicate writes");
        check(facts[0].metadata.at("tags").at(2)==note.event,"note provenance");
        auto source = agent.memory().get(facts[0].metadata.at("tags").at(1).get<std::string>());
        check(source.ok() && source.value.system.lifecycle_status=="active_deep" &&
              source.value.llm_content.at("events").at(1)=="Speaker: Baik.","episode contents");
        auto ordinary = agent.begin("Ingat apa yang saya katakan tentang ZULU?",4096);
        agent.acknowledge(ordinary.event,"Saya belum tahu.",true);
        check(records(agent,"fact").size()==1,"ordinary question became a fact");
        agent.clear();
        auto query = agent.begin("Apa warna nila favorit saya?",4096);
        check(!contains(query,"Halo juga!") && !contains(query,"ZULU"),"session reset");
        check(contains(query,"nila safir"),"memory recall after clear");
        agent.acknowledge(query.event,"",false);
    }
    Conversation reopened(tmp.dir.string());
    check(records(reopened,"behavior").size()==catalog,"catalog duplicated");
    auto recall = reopened.begin("warna nila",4096);
    check(contains(recall,"nila safir"),"memory recall after reopen");
    reopened.acknowledge(recall.event,"",false);
    auto tool = reopened.begin("baca isi file",4096);
    check(std::find(tool.intents.begin(),tool.intents.end(),"tool.fs_read")==tool.intents.end(),"workspace guard");
    reopened.acknowledge(tool.event,"",false);
    std::cout << "PASS M1\n";
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
