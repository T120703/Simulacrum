#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
static void check(bool x,const char* why){if(!x)throw std::runtime_error(why);}
class VectorAdapter final:public EmbeddingAdapter {
public:
 bool initialize(const std::string&) override {return true;}bool ready() const override {return true;}
 int dimension() const override {return 3;}std::string identity_fingerprint() const override{return "test-vector";}
 std::vector<float> embed(const std::string& s) override {if(s.find("broken")!=std::string::npos)return {std::numeric_limits<float>::quiet_NaN(),1,0};if(s.find("red")!=std::string::npos)return {1,0,0};return {0,1,0};}
};
class SwitchingModel final : public EmbeddingAdapter {
public:
 std::string id="one";
 bool switch_mid_call=false;
 bool initialize(const std::string&) override{return true;}
 bool ready() const override{return true;}
 int dimension() const override{return 2;}
 std::string identity_fingerprint() const override{return id;}
 std::vector<float> embed(const std::string& text) override{
    if(switch_mid_call)id="changed";
    return id=="one"||text=="example"?std::vector<float>{1,0}:std::vector<float>{0,1};
 }
};
static void fingerprints(){
 for(const std::string policy:{"strict","refresh","ignore"}){
    auto model=std::make_shared<SwitchingModel>();
    IntentioConfig config;config.embedding.fingerprint_policy=policy;config.lexical_fallback=false;
    InMemoryIntentRetriever store(model,config);
    IntentPackConfig pack;pack.pack_id="id";
    IntentRecord row;row.key="test";row.pack_id="id";row.examples={"example"};
    store.upsert_group(pack,{row});
    SearchRequest q{"query","id",GateMode::Semantic,{}};
    check(store.search(q).front().accepted,"initial model");
    model->id="two";
    check(!store.search(q).front().accepted,"no stale model hits");
    q.text="example";
    check(store.search(q).front().accepted==(policy!="strict"),"strict locks original model");
    model->id="one";
    check(store.search(q).front().accepted,"original model restored");
    q.text="new";model->switch_mid_call=true;
    bool rejected=false;
    try{store.search(q);}catch(const std::runtime_error&){rejected=true;}
    check(rejected&&!store.cached_queries(),"mid-query model change invalidates cache");
 }
}
class ReverseScores final : public RerankerAdapter {
public:
 std::vector<IntentMatch> rerank(const std::string&,std::vector<IntentMatch> matches) override {
    for(auto& m:matches)m.score=m.key=="red"?0.f:1.f;
    return matches;
 }
};
static void lazy_manifest(){
 namespace fs=std::filesystem;
 auto path=fs::temp_directory_path()/("consilium-pack-"+std::to_string(
    std::chrono::steady_clock::now().time_since_epoch().count()));
 IntentPackConfig pack;
 pack.pack_id="p";pack.file_backed=true;pack.storage=path.string();
 pack.intent_keys={"hello"};pack.ram_budget_bytes=1024;
 InMemoryIntentRetriever store;
 store.upsert_group(pack,{});
 check(store.open_groups()==0,"registration must not read storage");
 SearchRequest q{"hello","p",GateMode::Lexical,{}};
 try{
    std::ofstream(path)<<R"([{"pack_id":"p","key":"other","patterns":["hello"]}])";
    bool rejected=false;
    try{store.search(q);}catch(const std::runtime_error& e){
        rejected=std::string(e.what()).find("unexpected intent")!=std::string::npos;
    }
    check(rejected,"manifest mismatch rejected");
    std::ofstream(path)<<R"([{"pack_id":"p","key":"hello","patterns":["hello"]}])";
    check(store.search(q).front().accepted,"load after correcting storage");
    for(int i=0;i<20;++i){
        q.text="hello "+std::to_string(i);
        store.search(q);
        check(store.resident_bytes()<=pack.ram_budget_bytes,"aggregate pack cache budget");
    }
 }catch(...){fs::remove(path);throw;}
 fs::remove(path);
}
int main(){try{fingerprints();lazy_manifest();
 IntentioConfig c;c.max_open_packs=1;c.query_cache_size=1;c.ram_budget_bytes=1024;c.embedding.mrl_dimension=2;
 auto adapter=std::make_shared<VectorAdapter>();InMemoryIntentRetriever store(adapter,c);
 IntentPackConfig p;p.pack_id="p";IntentRecord red;red.key="red";red.pack_id="p";red.examples={"red"};red.threshold=0.8f;store.upsert_group(p,{red});
 SearchRequest query;query.pack_id="p";query.text="red";query.mode=GateMode::Semantic;check(store.search(query)[0].accepted,"semantic cosine");check(store.cached_queries()==1,"query cached");check(store.resident_bytes()<=1024,"cache and pack share budget");query.text="broken";auto invalid=store.search(query);check(!invalid.empty()&&std::isfinite(invalid[0].score),"NaN sanitized");check(store.cached_queries()==1,"LRU bound");
 query.text="red";query.mode=GateMode::Lexical;check(store.search(query).front().accepted,"lexical fallback independent of embeddings");store.invalidate_cache();check(store.cached_queries()==0,"invalidation");
 IntentPackConfig q;q.pack_id="q";IntentRecord blue;blue.key="blue";blue.pack_id="q";blue.patterns={"blue"};store.upsert_group(q,{blue});check(store.open_groups()<=1,"open pack budget");store.pin_group("p");check(store.search({"red","p",GateMode::Lexical,{}}).front().accepted,"pinned pack searchable");store.remove_group("p");check(store.search({"red","p",GateMode::Lexical,{}}).empty(),"removed pack inaccessible");
 InMemoryIntentRetriever ranked(nullptr,c,std::make_shared<ReverseScores>());
 blue.pack_id="p";
 ranked.upsert_group(p,{red,blue});
 query.scoring.use_reranker=true;
 auto result=ranked.search(query);
 check(result.size()==2&&result[0].key=="blue"&&result[0].accepted&&!result[1].accepted,
       "final scores determine acceptance");
 IntentPackConfig bounded;bounded.pack_id="p";bounded.ram_budget_bytes=1;bounded.read_only=true;
 InMemoryIntentRetriever limited;
 limited.upsert_group(bounded,{red});
 check(limited.search({"red","p",GateMode::Lexical,{}}).front().accepted&&limited.open_groups()==0,"oversized pack transient");
 bool pin_denied=false;
 try{limited.pin_group("p");}catch(const std::length_error&){pin_denied=true;}
 check(pin_denied&&limited.open_groups()==0,"oversized pin refused");
 bool refused=false;try{limited.remove_group("p");}catch(const std::logic_error&){refused=true;}
 check(refused,"read-only pack protected");
 std::cout<<"[PASS] retriever\n";
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
