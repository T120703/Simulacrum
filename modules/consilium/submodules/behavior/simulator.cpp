#include "consilium/behavior.hpp"
#include "memoria/runtime/machina_embedding_adapter.hpp"
#include "httplib.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <mutex>
#include <numeric>

using namespace simulacrum;
using namespace consilium::behavior;
namespace fs=std::filesystem;
using namespace std::chrono_literals;

namespace {
const fs::path root=ROOT, ui=root/"experiments/persona/conversation";
struct Temporary {
    fs::path path=fs::temp_directory_path()/("lam-lab-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { if (!fs::create_directory(path)) throw std::runtime_error("Temporary directory unavailable"); }
    ~Temporary() { std::error_code ec; fs::remove_all(path,ec); }
};

void populate(memoria::MemoriaStore& store) {
    std::map<std::string,std::string> ids;
    for (auto file : {root/"modules/memoria/examples/behavior_lam.json",ui/"catalog.json"}) {
        auto data=Json::parse(std::ifstream(file));
        for (std::string type : {"pattern","exemplar","compatibility"}) {
            auto group=type=="compatibility" ? type : type+"s";
            if (!data.contains(group)) continue;
            for (auto& record : data.at(group)) {
                auto added=store.add("behavior."+type,record);
                if (!added) throw std::runtime_error(added.error_message);
                const auto& m=added.value.metadata;
                const auto& id=added.value.system.memory_id;
                if (type=="pattern") ids.emplace(m.at("pattern_id").get<std::string>(),id);
                if (type=="exemplar") {
                    auto link=[&](const std::string& pattern) {
                        auto result=store.link(id,ids.at(pattern),memoria::RelationType::Supports);
                        if (!result) throw std::runtime_error(result.error_message);
                    };
                    link(m.at("primary_pattern"));
                    for (auto& entry : m.at("secondary_patterns").items()) link(entry.key());
                }
            }
        }
    }
}

double cosine(const std::vector<float>& a,const std::vector<float>& b) {
    if (a.empty()) return 0;
    if (a.size()!=b.size()) throw std::runtime_error("Dimensi embedding berubah");
    auto dot=[](auto& x,auto& y){return std::inner_product(x.begin(),x.end(),y.begin(),0.);};
    double norm=std::sqrt(dot(a,a)*dot(b,b));
    if (!(norm>0)) throw std::runtime_error("Embedding kosong");
    return std::clamp(dot(a,b)/norm,0.,1.);
}

struct Conversation {
    std::chrono::steady_clock::time_point now{};
    std::unique_ptr<persona::Persona> lam;
    Session session;
    std::vector<float> last;
    std::set<std::string> emotions;
    Json history=Json::array();
    explicit Conversation(memoria::MemoriaStore& store)
        : session(store,Json::parse(std::ifstream(root/"config/consilium/behavior/expression_dimensions.json")),
                  Json::parse(std::ifstream(root/"config/persona/traits.json"))) {
        persona::Config cfg;
        cfg.clock=[this]{return now;};
        cfg.profile_path=root/"config/persona/profiles/lam.json";
        lam=std::make_unique<persona::Persona>(cfg);
        for (auto& e : lam->state().emotion.emotions) emotions.insert(e.id);
    }
    Json send(const Json& input,memoria::EmbeddingAdapter& adapter) {
        Context c;
        c.query=input.at("query");
        c.topic=input.value("topic","");
        c.intent=input.value("intent","");
        c.goal=input.value("goal","");
        c.tags=input.at("tags").get<std::set<std::string>>();
        c.voice=input.value("voice",false);
        c.interrupted=input.value("interrupted",false);
        c.relation_similarity=input.value("relation",0.);
        c.explain=true;
        c.lexical_only=false;
        double gap=input.at("gap");
        if (gap<0 || gap>600 || c.relation_similarity<0 || c.relation_similarity>1 ||
            c.query.size()>1500 || c.query.find_first_not_of(" \n\t\r")==std::string::npos)
            throw std::invalid_argument("Periksa pesan, jeda dan relasi");
        persona::Stimulus impulses;
        const auto& stimulus=input.at("stimulus");
        if (!stimulus.is_object()) throw std::invalid_argument("Stimulus tidak valid");
        for (const auto& [id,v] : stimulus.items()) {
            if (!emotions.count(id) || !v.is_number() || v<0 || v>1) throw std::invalid_argument("Stimulus tidak valid: "+id);
            impulses.push_back({id,v.get<double>()});
        }
        c.query_embedding=adapter.embed_query(c.query);
        auto semantic=adapter.embed_query(c.query,memoria::EmbeddingTask::SentenceSimilarity);
        if (c.query_embedding.empty() || semantic.empty()) throw std::runtime_error("Embedding gagal");
        c.semantic_similarity=cosine(last,semantic);
        now+=std::chrono::milliseconds(std::llround(gap*1000));
        lam->stimulate(impulses);
        now+=500ms;
        auto state=lam->state();
        auto p=session.preview(state,c);
        Values internal;
        for (const auto& e : state.emotion.emotions) internal[e.id]=e.intensity;
        Json row={{"turn",history.size()+1},{"input",input},{"time",state.emotion.timestamp_ms},
            {"semantic",c.semantic_similarity},{"continuity",p.continuity},{"primary",p.primary},
            {"secondary",p.secondary},{"exemplar",p.exemplar},{"score",p.score},{"response",p.response},
            {"guidance",p.guidance},{"trace",p.trace},{"baseline",p.baseline},{"opening",p.opening},
            {"main",p.main},{"closing",p.closing},{"target",p.target},{"internal",internal},
            {"expressed",p.expressed},{"vigilance",state.emotion.vigilance}};
        session.commit(p);
        last=std::move(semantic);
        history.push_back(row);
        return row;
    }
};
}

int main(int argc,char** argv) try {
    bool test=argc>1 && std::string(argv[1])=="--self-test";
    int port=argc>1 && !test ? std::stoi(argv[1]) : 8787;
    std::string config=argc>2 ? argv[2] : ROOT "/config/embedding.machina.json";
    auto adapter=std::make_shared<memoria::MachinaEmbeddingAdapter>();
    if (!adapter->initialize(config)) throw std::runtime_error("Gagal memuat model embedding "+config);
    Temporary dir;
    memoria::MemoriaStore store;
    memoria::MemoriaConfig cfg;
    cfg.storage_dir=dir.path.string();
    cfg.embedding_prompt=memoria::EmbeddingPromptProfile::embedding_gemma2();
    auto opened=store.open(cfg,adapter);
    if (!opened) throw std::runtime_error(opened.error_message);
    populate(store);
    auto chat=std::make_unique<Conversation>(store);
    if (test) {
        auto run=[&](std::string message,Json stimulus,Json tags=Json::array()){
            Json result=chat->send({{"query",message},{"stimulus",stimulus},{"gap",2},{"tags",tags}},*adapter);
            std::cout<<result.at("exemplar")<<" score="<<result.at("score")<<" semantic="<<result.at("semantic")<<'\n';
            return result;
        };
        auto first=run("Kamu kalah main lagi. Berani tanding ulang?",{{"amusement",.85}});
        auto second=run("Aku kelelahan mencari kegagalan kompilasi sampai tengah malam.",
                        {{"compassion",.85},{"affection",.65},{"confidence",.5}});
        auto third=run("Darurat, aku butuh bantuan sekarang!",{{"fear",.7}},{"urgent_danger"});
        if (first.at("exemplar")!="lam.play.001" || second.at("exemplar")!="lam.care.001" ||
            third.at("exemplar")!="lam.focus.001" || third.at("opening").at("teasing")!=0 ||
            second.at("trace").at("matches").at("lam.care.001").at("vector")<=0 ||
            second.at("semantic")<=0 || second.at("target").size()!=20)
            throw std::runtime_error("Simulator embedding test failed");
        return 0;
    }
    std::mutex lock;
    httplib::Server server;
    std::string host="127.0.0.1:"+std::to_string(port);
    server.set_payload_max_length(16384);
    server.set_default_headers({{"Cache-Control","no-store"},{"X-Frame-Options","DENY"}});
    server.Get("/",[](auto&,auto& res){
        std::ifstream file(ui/"index.html");
        res.set_content(std::string(std::istreambuf_iterator<char>(file),{}),"text/html; charset=utf-8");
    });
    auto info=[&]() -> Json {
        return {{"model",fs::path(Json::parse(std::ifstream(config)).at("path").get<std::string>()).stem().string()},
                {"dimension",adapter->effective_dimension()},{"emotions",chat->emotions},{"history",chat->history}};
    };
    server.Get("/state",[&](const httplib::Request& req,httplib::Response& res){
        if (req.get_header_value("Host")!=host) {res.status=403;return;}
        std::lock_guard<std::mutex> guard(lock);
        res.set_content(info().dump(),"application/json");
    });
    server.Post("/(turn|reset)",[&](const httplib::Request& req,httplib::Response& res){
        if (req.get_header_value("Host")!=host || req.get_header_value("Content-Type")!="application/json" ||
            (req.has_header("Origin") && req.get_header_value("Origin")!="http://"+host)) {res.status=403;return;}
        std::lock_guard<std::mutex> guard(lock);
        try {
            auto data=Json::parse(req.body);
            if (data.at("revision")!=chat->history.size()) throw std::runtime_error("Riwayat berubah. Muat ulang halaman.");
            if (req.path=="/reset") {
                chat=std::make_unique<Conversation>(store);
                res.set_content(info().dump(),"application/json");
            } else res.set_content(chat->send(data,*adapter).dump(),"application/json");
        } catch (const std::exception& e) {
            res.status=400;
            res.set_content(Json{{"error",e.what()}}.dump(),"application/json");
        }
    });
    if (!server.bind_to_port("127.0.0.1",port)) throw std::runtime_error("Port tidak tersedia");
    std::cout<<"Lam • http://"<<host<<" • "<<adapter->effective_dimension()<<" dimensions"<<std::endl;
    if (!server.listen_after_bind()) return 1;
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
