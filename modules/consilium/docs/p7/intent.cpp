#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;

void check(bool ok,const char* reason){
    if(!ok)throw std::runtime_error(reason);
}
struct CountingStore final : IIntentRetriever {
    InMemoryIntentRetriever delegate;
    mutable size_t calls=0;
    void upsert_group(const IntentPackConfig& pack,const std::vector<IntentRecord>& rows) override {
        delegate.upsert_group(pack,rows);
    }
    void pin_group(const std::string& id) override {delegate.pin_group(id);}
    void unpin_group(const std::string& id) override {delegate.unpin_group(id);}
    void remove_group(const std::string& id) override {delegate.remove_group(id);}
    bool ready() const override {return delegate.ready();}
    void invalidate_cache() override {delegate.invalidate_cache();}
    std::vector<IntentMatch> search(const SearchRequest& request) const override {
        ++calls;
        return delegate.search(request);
    }
};

int main() {
    const auto input = R"({"schema_version":1,"depth":4294967296,"lane":"x","packs":["p"]})";
    bool invalid=false;
    try{(void)parse_gate_config(input);}catch(const std::exception&){invalid=true;}
    check(invalid,"overflowing depth accepted");
    IntentRecord row;
    row.pack_id = "a";
    row.key = "start";
    row.patterns = {"hello"};
    IntentPackConfig a, b;
    a.pack_id = "a";
    b.pack_id = "b";
    DerivedIntent derived;
    derived.key = "follow";
    derived.when.conditions.push_back({"a", StateOp::Active, "", ConditionSource::Group, 0});
    b.derived.push_back(derived);
    for (bool reverse : {false, true}) {
        PipelineDefinitions defs;
        GateConfig gate;
        gate.lane = "test";
        gate.mode = GateMode::Lexical;
        gate.packs = {"a", "b"};
        if (reverse) std::swap(gate.packs[0], gate.packs[1]);
        defs.config.gates = {gate};
        defs.packs = {a, b};
        defs.records = {row};
        IntentQuery query;
        query.text = "hello";
        auto result = IntentPipeline(defs).process(query);
        check(result.intent.active_count==2,"group order changed activation");
        defs.packs.back().derived.front().when.conditions.front().op=StateOp::NotActive;
        check(IntentPipeline(defs).process(query).intent.active_count==1,"premature negative activation");
        defs.packs.front().intent_guards["start"].conditions.push_back(
            {"b",StateOp::Active,"",ConditionSource::Group,0});
        bool cycle=false;
        try{validate_links(defs);}catch(const std::runtime_error&){cycle=true;}
        check(cycle,"group cycle accepted");
    }
    PipelineDefinitions guarded;
    IntentPackConfig filtered = a;
    GateConfig gate;
    gate.lane = "guard";
    gate.mode = GateMode::Lexical;
    gate.packs = {"a"};
    gate.scoring.top_k = 1;
    guarded.config.gates = {gate};
    for (auto key : {"first", "second", "third"}) {
        IntentRecord candidate = row;
        candidate.key = key;
        guarded.records.push_back(candidate);
        filtered.intent_guards[key].conditions.push_back(
            {"missing", StateOp::Exists, "", ConditionSource::State, 0});
    }
    guarded.packs = {filtered};
    IntentQuery query;
    query.text = "hello";
    auto result = IntentPipeline(guarded).process(query);
    size_t rejected = 0;
    for (const auto& match : result.intent.matches) rejected += !match.accepted;
    check(rejected==1,"too many rejected matches after guards");
    InMemoryIntentRetriever store;
    store.upsert_group(a, {row});
    auto match = store.search({"hello", "a", GateMode::Semantic, {}}).at(0);
    check(match.accepted&&match.source==MatchSource::Lexical,"legacy fallback");
    SearchRequest strict{"hello","a",GateMode::Semantic,{}};
    strict.semantic_fallback=false;
    check(!store.search(strict).at(0).accepted,"semantic fallback disabled");
    auto cfg=parse_intentio_config(R"({"schema_version":1,"cache":{"semantic_fallback":false,"frame_cache_size":2}})");
    check(cfg.frame_cache_size==2&&cfg.semantic_fallback==false,"frame config");
    auto counted=std::make_shared<CountingStore>();
    counted->upsert_group(a,{row});
    cfg.split.enabled=true;
    cfg.split.min_clause_chars=1;
    cfg.gates={gate};
    PipelineDefinitions frame;
    frame.config=cfg;
    frame.packs={a};
    frame.records={row};
    IntentPipeline pipeline(frame,counted);
    query.text="hello;hello;second;hello;third;second";
    check(pipeline.process(query).intent.units.size()==6&&counted->calls==4,"frame LRU");
    query.text="hello";
    pipeline.process(query);
    check(counted->calls==5,"frame cache escaped process");
}
