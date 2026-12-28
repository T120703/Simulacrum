#pragma once
#include "runtime_fixture.hpp"
#include <algorithm>

// Test-only adapter. Memoria's classification request has no per-pack instruction field.
class FactorRetriever final : public ci::IIntentRetriever {
    using Parent = consilium::runtime::MemoriaIntentRetriever;
    Parent store;
    std::map<std::string,std::string> instructions;
public:
    FactorRetriever(memoria::MemoriaStore& db, const std::map<std::string,std::string>& bindings,
                    std::map<std::string,std::string> prompts)
        : store(db,bindings), instructions(std::move(prompts)) {}

    void upsert_group(const ci::IntentPackConfig& p,const std::vector<ci::IntentRecord>& r) override { store.upsert_group(p,r); }
    void remove_group(const std::string& s) override { store.remove_group(s); }
    void pin_group(const std::string& s) override { store.pin_group(s); }
    void unpin_group(const std::string& s) override { store.unpin_group(s); }
    bool ready() const override { return store.ready(); }
    void invalidate_cache() override { store.invalidate_cache(); }
    std::vector<ci::IntentMatch> search(const ci::SearchRequest& input) const override {
        auto q = input;
        q.text = instructions.at(q.pack_id) + "\n" + input.text;
        auto matches = store.search(q);
        // Native top_k limits rejected matches. Limit the returned factors per lane as well.
        if (matches.size()>q.scoring.top_k) matches.resize(q.scoring.top_k);
        return matches;
    }
};

inline void add_factor_sectors(memoria::MemoriaConfig& cfg, const Temp& tmp,
                               const std::map<std::string,std::string>& prompts,
                               std::map<std::string,std::string>& bindings) {
    auto file = tmp.dir/"schema.json";
    std::ifstream in(file);
    auto schema = memoria::Json::parse(in);
    for (const auto& [name, prompt] : prompts) {
        auto t = schema["templates"]["chat.intent"];
        t["memory_system"]["sector_id"] = name;
        t["memory_system"]["id_prefix"] = "F"+std::to_string(bindings.size())+"-";
        schema["sectors"][name] = schema["sectors"]["intent"];
        bindings[name] = "factor."+name;
        schema["templates"][bindings[name]] = t;
        cfg.sector_namespaces[name] = "intentio";
    }
    std::ofstream(file) << schema.dump();
}
