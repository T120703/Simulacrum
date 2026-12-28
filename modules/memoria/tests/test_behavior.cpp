#include "memoria/memoria.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
using namespace simulacrum::memoria;
namespace fs = std::filesystem;

#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)

// Identical vectors make the result depend on metadata, not embedding quality.
class TestEmbedder final : public EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    EmbeddingIdentityInfo identity() const override {
        EmbeddingIdentityInfo info;
        info.model_id = "memoria-e2e-mock";
        info.model_version = "1";
        info.dimension = 4;
        info.normalize = true;
        return info;
    }
    std::vector<float> embed(const std::string&) override { return {0.5f, 0.5f, 0.5f, 0.5f}; }
};

void run(const fs::path& dir, const char* fixture) {
    MemoriaConfig cfg;
    cfg.storage_dir=dir.string();
    cfg.fingerprint_policy=FingerprintMismatchPolicy::LexicalFallback;
    MemoriaStore store;
    auto adapter=std::make_shared<TestEmbedder>();
    CHECK(store.open(cfg,adapter));
    const auto data=Json::parse(std::ifstream(fixture));
    std::map<std::string,std::string> ids;
    for (const auto& p : data.at("patterns")) {
        auto result=store.add("behavior.pattern",p);
        if (!result) throw std::runtime_error(result.error_message);
        const auto& record=result.value;
        CHECK(record.system.sector_id=="behavior");
        CHECK(record.metadata.at("activation")=="manual");
        CHECK(store.schema().render_record(record).empty());
        CHECK(ids.emplace(record.metadata.at("pattern_id").get<std::string>(),record.system.memory_id).second);
    }
    std::vector<std::string> samples;
    for (const auto& e : data.at("exemplars")) {
        auto result=store.add("behavior.exemplar",e);
        if (!result) throw std::runtime_error(result.error_message);
        const auto& r=result.value;
        samples.push_back(r.system.memory_id);
        const auto text=store.schema().extract_embed_text("behavior.exemplar",r);
        CHECK(text.find(r.llm_content.at("input").get<std::string>())!=std::string::npos);
        CHECK(text.find(r.llm_content.at("response").get<std::string>())==std::string::npos);
        CHECK(store.link(samples.back(),ids.at(r.metadata.at("primary_pattern").get<std::string>()),RelationType::Supports));
        for (const auto& secondary : r.metadata.at("secondary_patterns").items())
            CHECK(store.link(samples.back(),ids.at(secondary.key()),RelationType::Supports));
    }
    store.close();
    CHECK(store.open(cfg,adapter));
    auto first=store.get(samples.at(0));
    CHECK(first && first.value.metadata.at("secondary_patterns").at("lam.practical_care")==0.8);
    CHECK(store.get(samples.at(1)).value.metadata.at("secondary_patterns").empty());
    GraphQuery q;
    q.relations={RelationType::Supports};
    q.direction=TraverseDirection::Outgoing;
    q.max_depth=1;
    auto graph=store.traverse({samples.at(0)},q);
    CHECK(graph && graph.value.nodes.size()==3);
    q.direction=TraverseDirection::Incoming;
    auto secondary=store.traverse({ids.at("lam.practical_care")},q);
    CHECK(secondary && secondary.value.nodes.size()==1);
    CHECK(secondary.value.edges.at(0).source_id==samples.at(0));
    SearchQuery query;
    query.sectors={"behavior"};
    query.template_ids={"behavior.exemplar"};
    query.lexical_only=true;

    auto hits=store.search("kompilasi",query);
    CHECK(hits && !hits.value.hits.empty() && hits.value.hits.front().record.system.memory_id==samples[0]);
    CHECK(hits.value.hits.front().record.metadata.at("primary_pattern")=="lam.indirect_concern");
    query.lexical_only=false;
    query.allow_lexical_fallback=false;
    query.filters={{"metadata.primary_pattern",MetadataCondition::Op::Equals,{"lam.indirect_concern"}}};
    hits=store.search("kompilasi",query);
    CHECK(hits && hits.value.hits.size()==2);
    query.filters.front().values={"lam.practical_care"};
    hits=store.search("kompilasi",query);
    CHECK(hits && hits.value.hits.empty());
    query.template_ids={"behavior.pattern"};
    query.filters.clear();
    query.lexical_only=true;
    hits=store.search("kelelahan",query);
    CHECK(hits && !hits.value.hits.empty());

    auto bad=data.at("exemplars").at(0);
    auto& m=bad["metadata"];
    auto reject=[&]{CHECK(!store.schema().materialize_and_validate("behavior.exemplar",bad));};
    m.erase("primary_pattern");
    reject();
    m["primary_pattern"]="lam.practical_care";
    reject();
    m["primary_pattern"]="lam.indirect_concern";
    for (const Json& invalid : Json::array({0,-0.1,1.1,"high",true,nullptr})) {
        m["secondary_patterns"]["lam.practical_care"]=invalid;
        reject();
    }
    m["secondary_patterns"]=Json::object();
    m["inject_to_llm"]=true;
    reject();
    m["inject_to_llm"]=false;
    m["emotion"]["joy"]=1.5;
    reject();
    auto pattern=data.at("patterns").at(0);
    pattern["metadata"]["emotion"]["anger"]["min"]=0.9;
    CHECK(!store.schema().materialize_and_validate("behavior.pattern",pattern));
}

int main(int argc,char** argv) {
    if (argc!=2) return 1;
    const auto dir=fs::temp_directory_path()/("memoria-behavior-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(dir)) return 1;
    int code=0;
    try { run(dir,argv[1]); }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; code=1; }
    fs::remove_all(dir);
    return code;
}
