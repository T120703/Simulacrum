// JSON-lines harness. No gold labels or dialogue policy enter the worker.
#include "factor_retriever.hpp"
#include "runtime_fixture.hpp"
#include "memoria/runtime/machina_embedding_adapter.hpp"
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <iostream>
#include <fstream>
using namespace simulacrum;
using namespace consilium::intentio;
using Json = nlohmann::json;

// The negative retriever repeats the same query and document for each record.
// Cache model inputs after prompt formatting for this single-model process only.
static size_t model_calls = 0;
class CachedModel final : public memoria::EmbeddingAdapter {
    memoria::MachinaEmbeddingAdapter model;
    std::map<std::string, std::vector<float>> vectors;
public:
    bool initialize(const std::string& path) override {
        vectors.clear();
        if (!model.initialize(path)) return false;
        set_prompt_profile(model.prompt_profile());
        return true;
    }
    bool ready() const override { return model.ready(); }
    int32_t dimension() const override { return model.dimension(); }
    memoria::EmbeddingIdentityInfo identity() const override { return model.identity(); }
    std::vector<float> embed(const std::string& text) override {
        auto it = vectors.find(text);
        if (it != vectors.end()) return it->second;
        auto v = model.embed(text);
        ++model_calls;
        if (v.size() != 768) throw std::runtime_error("invalid model vector");
        vectors.emplace(text, v);
        return v;
    }
};

int main(int argc, char** argv) try {
    const char* path = std::getenv("CONTEXTUS_EMBEDDING_CONFIG");
    const bool use_db = argc == 3 && std::string(argv[2]) == "memoria";
    memoria::EmbeddingAdapter::Ptr model;
    if (std::getenv("CONTEXTUS_TEST_VECTOR_CACHE")) model = std::make_shared<CachedModel>();
    else model = std::make_shared<memoria::MachinaEmbeddingAdapter>();
    if ((argc != 2 && !use_db) || !path || !model->initialize(path))
        throw std::runtime_error("Need definitions and CONTEXTUS_EMBEDDING_CONFIG");
    std::map<std::string, std::vector<float>> cache;
    auto embed = std::make_shared<CallbackEmbeddingAdapter>(768, "natural-live",
        [&](const std::string& text) {
            auto [it, fresh] = cache.try_emplace(text);
            if (fresh) it->second = model->embed(text);
            if (it->second.size()!=768) throw std::runtime_error("invalid dimension");
            return it->second;
        });
    std::ifstream file(argv[1]);
    auto configs = Json::parse(file);
    std::map<std::string,std::string> prompts, bindings{{"scores","chat.intent"}};
    if (configs.contains("instructions")) {
        prompts = configs.at("instructions").get<decltype(prompts)>();
        configs.erase("instructions");
    }
    Temp tmp;
    memoria::MemoriaStore db;
    std::shared_ptr<IIntentRetriever> backend;
    if (use_db) {
        auto cfg = test_config(tmp);
        cfg.storage_dir = (tmp.dir / "db").string();
        require(configs.at("whole").at("records") == configs.at("clauses").at("records"),
                "shared pack needs identical reference records");
        if (!prompts.empty()) add_factor_sectors(cfg,tmp,prompts,bindings);
        auto opened = db.open(cfg, model);
        require(opened.ok(), opened.error_message);
        require(!db.is_lexical_only(), "Memoria vector search unavailable");
        backend = std::make_shared<consilium::runtime::MemoriaIntentRetriever>(db, bindings);
    }
    std::map<std::string, std::unique_ptr<IntentRecognizer>> engines;
    for (auto& [name, config] : configs.items()) {
        auto defs = std::make_shared<IntentDefinitionSet>(parse_definitions(config.dump()));
        std::shared_ptr<IIntentRetriever> store = backend;
        if (name=="factors")
            store = std::make_shared<FactorRetriever>(db,bindings,prompts);
        if (!store) store = std::make_shared<InMemoryIntentRetriever>(embed, defs->config);
        for (const auto& pack : defs->packs) {
            std::vector<IntentRecord> records;
            for (const auto& r : defs->records)
                if (r.pack_id == pack.pack_id) records.push_back(r);
            if (use_db && (records.empty() || name == "clauses")) continue;
            store->upsert_group(pack, records);
        }
        engines[name] = std::make_unique<IntentRecognizer>(store, defs);
    }
    if (use_db) {
        require(db.flush().ok(), "Memoria flush failed");
        auto rows = db.list_sector("intent");
        require(rows && rows.value.size() == configs.at("whole").at("records").size(),
                "incomplete Memoria intent sector");
        std::cerr << rows.value.size() << " Memoria records loaded\n";
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        auto data = Json::parse(line);
        IntentQuery q;
        q.text = data.at("text").get<std::string>();
        q.state.data = data.at("state").get<decltype(q.state.data)>();
        auto before = model_calls;
        auto result = engines.at(data.at("engine").get<std::string>())->process(q);
        if (!result.ok()) throw std::runtime_error("native recognition failed");
        auto units = Json::array();
        for (const auto& unit : result.units) {
            auto hits = Json::object();
            for (const auto& m : unit.matches)
                if (m.accepted) hits[m.key] = m.score;
            units.push_back(hits);
        }
        if (data.value("measure",false)) {
            std::cout << Json{{"units",units},{"calls",model_calls-before}}.dump() << std::endl;
            continue;
        }
        std::cout << units.dump() << std::endl;
    }
    if (!use_db) std::cerr << cache.size() << " unique embeddings\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
