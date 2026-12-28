#include "consilium/behavior.hpp"
#include <fstream>
#include <iostream>
#include <cmath>
using namespace simulacrum;
using namespace consilium::behavior;
namespace fs=std::filesystem;
using namespace std::chrono_literals;
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while(false)

Json load(std::string path) { return Json::parse(std::ifstream(ROOT+path)); }
void show(const char* label,const Plan& p) {
    std::cout<<label<<"  "<<(p.primary.empty() ? "fallback" : p.primary)<<" "<<p.exemplar
             <<"  secondary="<<Json(p.secondary).dump()<<"  C="<<p.continuity<<'\n';
    for (auto id : {"warmth","teasing","directness"})
        std::cout<<"  "<<id<<"  "<<p.opening.at(id)<<" -> "<<p.main.at(id)<<" -> "<<p.closing.at(id)<<'\n';
    if (!p.response.empty()) std::cout<<"  "<<p.response<<'\n';
}
void run(const fs::path& dir) {
    memoria::MemoriaStore store;
    memoria::MemoriaConfig cfg;
    cfg.storage_dir=dir.string();
    auto opened=store.open(cfg);
    if (!opened) throw std::runtime_error(opened.error_message);
    auto data=load("/modules/memoria/examples/behavior_lam.json");
    std::map<std::string,std::string> ids;
    for (auto type : {"pattern","exemplar","compatibility"}) {
        std::string name=type;
        for (const auto& entry : data.at(name=="compatibility" ? name : name+"s")) {
            auto added=store.add("behavior."+name,entry);
            if (!added) throw std::runtime_error(added.error_message);
            auto& m=added.value.metadata;
            auto id=added.value.system.memory_id;
            if (name=="pattern") ids[m.at("pattern_id").get<std::string>()]=id;
            if (name=="exemplar") {
                CHECK(store.link(id,ids.at(m.at("primary_pattern")),memoria::RelationType::Supports));
                for (auto& item : m.at("secondary_patterns").items())
                    CHECK(store.link(id,ids.at(item.key()),memoria::RelationType::Supports));
            }
        }
    }
    auto bad=data.at("patterns").at(0);
    bad["metadata"]["expression_regulation"]["affection"]["amount"]=1.1;
    CHECK(!store.schema().materialize_and_validate("behavior.pattern",bad));
    bad=data.at("compatibility").at(0);
    bad["metadata"]["relation"]="invalid";
    CHECK(!store.schema().materialize_and_validate("behavior.compatibility",bad));

    auto now=std::chrono::steady_clock::time_point{};
    persona::Config config;
    config.profile_path=ROOT "/config/persona/profiles/lam.json";
    config.clock=[&]{return now;};
    persona::Persona lam(config);
    Session session(store,load("/config/consilium/behavior/expression_dimensions.json"),
                    load("/config/persona/traits.json"));
    Context c;
    c.topic="game"; c.goal="fun"; c.intent="chat";
    lam.stimulate({{"amusement",.85}});
    now+=500ms;
    auto fun=session.preview(lam.state(),c);
    show("Santai",fun);
    CHECK(fun.target.size()==20 && fun.target.at("teasing")>.4);
    session.commit(fun);
    now+=1s;
    lam.stimulate({{"compassion",.85},{"confidence",.5},{"affection",.65}});
    now+=500ms;
    auto state=lam.state();
    c.semantic_similarity=1; c.relation_similarity=1;
    auto continuation=session.preview(state,c);
    CHECK(std::abs(continuation.continuity-1)<1e-8);
    c.topic="build"; c.intent="assist"; c.goal="debug";
    c.query="kompilasi";
    c.semantic_similarity=0; c.relation_similarity=0;
    auto lexical=session.preview(state,c);
    CHECK(lexical.exemplar=="lam.care.001");
    CHECK(lexical.secondary.count("lam.proud_assertion"));
    CHECK(lexical.secondary.size()==2);
    CHECK(lexical.secondary.at("lam.proud_assertion")+lexical.secondary.at("lam.practical_care")<=.350001);
    c.tags={"urgent_danger"};
    CHECK(session.preview(state,c).primary.empty());
    c.tags={"user_exhaustion","serious"};
    auto care=session.preview(state,c);
    show("Serius",care);
    CHECK(care.primary=="lam.indirect_concern" && care.exemplar=="lam.care.001");
    CHECK(care.secondary.count("lam.practical_care") && !care.secondary.count("lam.proud_assertion"));
    CHECK(care.secondary.at("lam.practical_care")<=.35);
    CHECK(care.opening.at("teasing")==0 && care.closing.at("sarcasm")==0);
    CHECK(care.target.at("directness")>care.baseline.at("directness"));
    for (auto& e : lam.state().emotion.emotions)
        if (e.id=="affection") CHECK(e.intensity>0 && std::abs(care.expressed.at(e.id)-.4*e.intensity)<1e-8);
    CHECK(session.preview(state,c).opening==care.opening);
    Context other=c; other.language="en";
    CHECK(session.preview(state,other).primary.empty());
    session.commit(care,Phase::Main);
    bool stale=false;
    try { session.commit(lexical); } catch (const std::logic_error&) { stale=true; }
    CHECK(stale && session.preview(state,c).primary.empty());
    now+=1s;
    c.tags={"urgent_danger"};
    auto urgent=session.preview(lam.state(),c);
    show("Mendesak",urgent);
    CHECK(urgent.primary.empty() && urgent.opening==urgent.target);
    session.commit(urgent);
    now+=45s;
    c.tags.clear(); c.query.clear();
    auto text=session.preview(lam.state(),c);
    c.voice=true;
    auto voice=session.preview(lam.state(),c);
    CHECK(std::abs(voice.opening.at("warmth")-voice.target.at("warmth"))<
          std::abs(text.opening.at("warmth")-text.target.at("warmth")));
    now+=80s;
    auto idle=session.preview(lam.state(),c);
    CHECK(idle.opening==idle.target);
    session.commit(idle);
    c.tags={"user_exhaustion"};
    CHECK(!session.preview(lam.state(),c).primary.empty());
}
int main() {
    auto path=fs::temp_directory_path()/("lam-session-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(path)) return 2;
    int code=0;
    try { run(path); } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; code=1; }
    fs::remove_all(path);
    return code;
}
