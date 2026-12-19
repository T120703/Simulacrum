#include "consilium/runtime/memoria_intent_retriever.hpp"
#include "memoria/engine/memoria_store.hpp"
#include "consilium/intentio/pipeline/intent_pipeline.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
namespace ci = simulacrum::consilium::intentio;
namespace cm = simulacrum::memoria;
using simulacrum::consilium::runtime::MemoriaIntentRetriever;

namespace {
void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
struct CountingRanker final : cm::RerankerAdapter {
    int calls=0;
    bool ready() const override {return true;}
    std::string model_id() const override {return "test";}
    std::vector<float> score_pairs(const std::string&,const std::vector<std::string>& docs) override {
        ++calls;
        return std::vector<float>(docs.size(),0.9f);
    }
};
struct FixedVectors final : cm::EmbeddingAdapter {
    bool initialize(const std::string&) override{return true;}
    bool ready() const override{return true;}
    int32_t dimension() const override{return 4;}
    cm::EmbeddingIdentityInfo identity() const override{
        cm::EmbeddingIdentityInfo id;id.model_id="p6";id.dimension=4;return id;
    }
    std::vector<float> embed(const std::string&) override{return {1,0,0,0};}
};
struct Fixture {
    fs::path path;
    cm::MemoriaStore store;
    explicit Fixture(cm::EmbeddingAdapter::Ptr adapter=nullptr) {
        path = fs::temp_directory_path() / ("consilium-memoria-adapter-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
        std::ofstream(path / "schema.json") << R"({
          "version":2,
          "sectors":{"pack-alpha":{"residency":"on_demand","searchable":true}},
          "templates":{"intent.alpha":{
            "memory_system":{"sector_id":"pack-alpha","id_prefix":"IA-","searchable":true,
              "embed_fields":["llm_content.text"],"search_index_fields":["metadata.intent_key"]},
            "fields":{"metadata":{
              "intent_key":{"type":"string","required":true},
              "intent_pack":{"type":"string","required":true},
              "intent_threshold":{"type":"float","required":true},
              "intent_metadata":{"type":"string","required":true}
            },"llm_content":{"text":{"type":"string","required":true}}},
            "render":{"compact":"{llm_content.text}"}
          }}
        })";
        cm::MemoriaConfig config;
        config.sector_namespaces["pack-alpha"]="intentio";
        config.storage_dir = (path / "storage").string();
        config.search_sector_limits["pack-alpha"]=4*1024*1024;
        config.schema_paths = {(path / "schema.json").string()};
        auto result = store.open(config,adapter);
        require(result.ok(), "store open: " + result.error_message);
    }
    ~Fixture() { store.close(); std::error_code ec; fs::remove_all(path, ec); }
};
ci::IntentPackConfig pack() { ci::IntentPackConfig p; p.pack_id = "alpha"; return p; }
ci::IntentRecord record(std::string key, std::string text) {
    ci::IntentRecord r; r.key = std::move(key); r.pack_id = "alpha";
    r.examples = {std::move(text)}; r.threshold = 0.3f;
    r.metadata = {{"channel", "voice"}}; return r;
}
void test_search_persists_and_scopes() {
    Fixture f;
    MemoriaIntentRetriever adapter(f.store, {{"alpha", "intent.alpha"}});
    adapter.upsert_group(pack(), {record("greet", "hello friend")});
    auto stored = f.store.list_sector("pack-alpha");
    require(stored.ok() && stored.value.size() == 1, "upsert must write through Memoria");
    ci::SearchRequest q; q.pack_id = "alpha"; q.text = "hello friend";
    q.scoring.threshold = 0.01f;
    auto matches = adapter.search(q);
    require(!matches.empty(), "search should return persisted intent");
    require(matches.front().key == "greet" && matches.front().pack_id == "alpha", "match identity");
    require(matches.front().metadata.at("channel") == "voice", "metadata preserved");
    require(matches.front().source == ci::MatchSource::Hybrid, "hybrid provenance preserved");
    auto external=std::make_shared<MemoriaIntentRetriever>(f.store,std::map<std::string,std::string>{{"alpha","intent.alpha"}});
    ci::PipelineDefinitions defs;
    defs.packs={pack()};
    ci::GateConfig gate;gate.lane="main";gate.packs={"alpha"};defs.config.gates={gate};
    ci::IntentPipeline pipeline(defs,external);
    ci::IntentQuery query;query.text=q.text;
    require(!pipeline.process(query).intent.matches.empty(),"mount must preserve stored records");
    defs.records={record("other","different")};
    ci::IntentPipeline second(defs,external);
    auto after=f.store.list_sector("pack-alpha");
    require(after.ok()&&after.value.size()==1&&after.value.front().system.memory_id==stored.value.front().system.memory_id,
            "injected pipeline must not replace persisted records");
    std::vector<ci::IntentRecord> candidates;
    for(int i=0;i<18;++i)candidates.push_back(record("hit"+std::to_string(i),"hello friend"));
    adapter.upsert_group(pack(), candidates);
    q.scoring.top_k=1;
    q.scoring.threshold=0;
    auto hits=adapter.search(q);
    require(hits.size()==candidates.size() && hits.back().accepted,"top_k retains accepted intents");
    auto guarded=record("greet","hello friend");
    guarded.negative_examples={"ignore"};
    guarded.patterns={"hi"};
    adapter.upsert_group(pack(),{guarded});
    q.mode=ci::GateMode::Deterministic;q.text="hi";
    require(adapter.search(q).front().accepted,"deterministic record persisted");
    q.mode=ci::GateMode::Lexical;q.text="ignore hello friend";
    require(!adapter.search(q).front().accepted,"negative example preserved");
    q.mode=ci::GateMode::Hybrid;q.text="hello friend";
    auto ranker=std::make_shared<CountingRanker>();
    f.store.set_reranker(ranker);
    require(!adapter.search(q).empty()&&ranker->calls==0,"disabled reranker bypassed");
    q.scoring.use_reranker=true;
    require(!adapter.search(q).empty()&&ranker->calls==1,"custom recall ranks once");
    require(f.store.search(q.text).ok()&&ranker->calls==2,"Memoria default unchanged");
    q.mode=ci::GateMode::Semantic;
    require(adapter.search(q).empty(),"semantic search cannot return lexical fallback");
    q.scoring.use_reranker=false;
    q.semantic_fallback=true;
    require(adapter.search(q).at(0).source==ci::MatchSource::Lexical,"explicit semantic fallback");
    q.mode=ci::GateMode::Lexical;
    q.text="friend hello";
    require(adapter.search(q).at(0).score>0,"BM25 matches reordered terms");
    auto small=pack();
    small.ram_budget_bytes=1;
    bool refused=false;
    try{adapter.upsert_group(small,{});}catch(const std::length_error&){refused=true;}
    require(refused&&f.store.list_sector("pack-alpha").value.size()==1,"check budget before replacing data");
    defs.packs.front().ram_budget_bytes=4*1024*1024;
    defs.packs.front().read_only=true;
    ci::IntentPipeline protected_mount(defs,external);
    bool blocked=false;
    try{external->remove_group("alpha");}catch(const std::logic_error&){blocked=true;}
    require(blocked&&f.store.list_sector("pack-alpha").value.size()==1,"protected external deletion");
    blocked=false;
    try{external->upsert_group(pack(),{});}catch(const std::exception&){blocked=true;}
    require(blocked,"cannot replace protected pack");
    q.pack_id = "unknown";
    require(adapter.search(q).empty(), "unknown pack must not search unrestricted sectors");
}
} // namespace
int main() {
    try {
        test_search_persists_and_scopes();
        Fixture f(std::make_shared<FixedVectors>());
        MemoriaIntentRetriever adapter(f.store,{{"alpha","intent.alpha"}});
        auto positive=record("positive","test document");
        auto negative=record("negative","test document");
        negative.negative_examples={"different wording"};
        adapter.upsert_group(pack(),{positive,negative});
        const auto dir=f.path/"storage"/"intentio"/"pack-alpha";
        require(fs::is_regular_file(dir/"records.sqlite")&&fs::is_regular_file(dir/"vectors.sqlite"),
                "dedicated Intentio sector stores records and vectors together");
        ci::SearchRequest q{"semantic query","alpha",ci::GateMode::Semantic,{}};
        auto hits=adapter.search(q);
        require(hits.size()==2&&hits[0].key=="positive"&&hits[0].accepted&&
                hits[1].key=="negative"&&!hits[1].accepted&&hits[1].score==0,
                "semantic negative must suppress a paraphrase");
    }
    catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
    std::cout << "memoria adapter tests passed\n";
}
