#include "discretio.hpp"
#include "consilium/runtime/memoria_intent_retriever.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <map>

namespace simulacrum::contextus {
namespace {
namespace ci = consilium::intentio;
using Retriever = consilium::runtime::MemoriaIntentRetriever;
using Keys = std::vector<std::string>;
using State = decltype(ci::IntentQuery{}.state.data);
using J=nlohmann::json;
using Features=std::vector<double>;

struct Logistic {
    double bias;
    Features weights;
    explicit Logistic(const J& j):bias(j.at("bias")),weights(j.at("weights").get<Features>()) {}
    double operator()(const Features& x) const {
        double z=bias;
        if(weights.size()>x.size()) throw std::runtime_error("feature mismatch");
        for(size_t i=0;i<weights.size();++i) z+=weights[i]*x[i];
        return 1/(1+std::exp(-z));
    }
};

Features features(const J& r,const std::vector<std::string>& keys,size_t rank){
    const auto& h=r.at("whole");
    const auto& k=keys[rank];
    auto pos=k.find('_');
    const auto topic=k.substr(pos+1);
    bool ask=k.substr(0,pos)=="ask";
    double s=h.at(k), rival=h.at(keys[rank?0:1]);
    double opposite=h.at((ask?"give_":"ask_")+topic);
    double peak=0,local=0,compatible=0;
    for(const auto& u:r.at("units")){
        peak=std::max(peak,u.value(k,0.0));
        if(u.contains(topic)){
            local=1;
            if(u.contains("ask")==ask) compatible=1;
        }
    }
    auto active=r.at("baseline").get<std::set<std::string>>();
    double dialog=active.count(k), pending=!ask && r.value("pending","")==topic;
    double focus=r.value("focus","")==topic;
    double cue=h.contains("ask")==ask, blocked=h.contains("block");
    Features x={s,s-rival,s-opposite,1./(rank+1),peak,local,compatible,cue,blocked,
            double(h.contains("statement")),double(ask),dialog,pending,focus,
            double(r.at("phase")=="input"),s*dialog,local*cue,blocked*local,
            peak*compatible,pending*cue,(s-rival)*dialog};
    if(r.contains("negative")){
        double neg=r.at("negative").at(k);
        x.insert(x.end(),{neg,s-neg});
    }
    return x;
}

using Engine = std::unique_ptr<ci::IntentRecognizer>;

J run(const Engine& engine, const std::string& text, State state = {}) {
    ci::IntentQuery query;
    query.text = text;
    query.state.data = std::move(state);
    auto result = engine->process(query);
    if (!result.ok()) throw std::runtime_error("Consilium: " + result.error_message);
    J units = J::array();
    for (const auto& unit : result.units) {
        J hits = J::object();
        for (const auto& m : unit.matches)
            if (m.accepted) hits[m.key] = m.score;
        units.push_back(std::move(hits));
    }
    return units;
}

// Provision empty, dedicated sectors only. Never replace user records.
void provision(memoria::MemoriaStore& store, Retriever& adapter, const std::string& name,
               const ci::IntentDefinitionSet& defs) {
    auto listed = store.list_sector(store.schema().find_template(name)->policy.sector_id);
    if (!listed) throw std::runtime_error(listed.error_message);
    if (listed.value.empty()) {
        for (const auto& pack : defs.packs)
            if (pack.pack_id == "scores") adapter.upsert_group(pack, defs.records);
        auto status = store.flush();
        if (!status.ok()) throw std::runtime_error(status.error_message);
        return;
    }
    std::set<std::string> expected;
    for (const auto& record : defs.records)
        expected.insert(ci::serialize_pack_records({record}, "scores"));
    for (const auto& row : listed.value)
        if (row.system.template_id != name ||
            !expected.erase(row.metadata.at("intent_metadata").get<std::string>()))
            throw std::runtime_error("Discretio evidence differs from model: " + name);
    if (!expected.empty()) throw std::runtime_error("Incomplete Discretio sector: " + name);
}

struct Discretio {
    std::string pack;
    Keys keys, topics;
    Engine whole, clauses, dialogue, negative;
    J models;
    Logistic act, topic, interaction, pairwise;

    Discretio(memoria::MemoriaStore& store, const J& bundle, const std::string& output,
              const std::string& pos, const std::string& neg)
        : pack(output), keys(bundle.at("keys").get<Keys>()), models(bundle.at("models")),
          act(models.at("E25")), topic(models.at("E25").at("topic_model")),
          interaction(models.at("E3")), pairwise(models.at("E5")) {
        if (bundle.at("version") != 1 || bundle.at("dimension") != 768 ||
            store.is_lexical_only() || act.weights.size()!=23 || topic.weights.size()!=13 ||
            interaction.weights.size()!=21 || pairwise.weights.size()!=21)
            throw std::invalid_argument("Incompatible Discretio model or embedding backend");
        std::set<std::string> unique(keys.begin(), keys.end());
        if (unique.size()!=keys.size() || keys.size()<4)
            throw std::invalid_argument("Invalid Discretio keys");
        for (const auto& key : keys) {
            if (key.find("ask_")==0 && key.size()>4 && unique.count("give_"+key.substr(4)))
                topics.push_back(key.substr(4));
            double threshold=models.at("E25").at("thresholds").at(key);
            if (!(threshold>0 && threshold<=1)) throw std::invalid_argument("Invalid threshold");
        }
        if (topics.size()*2!=keys.size()) throw std::invalid_argument("Unpaired Discretio act");
        const Keys schema = {"similarity","margin","opposite_gap","reciprocal_rank","peak",
            "topic","compatible","cue","block","statement","ask","baseline","pending",
            "focus","input","similarity_baseline","topic_cue","block_topic","peak_compatible",
            "pending_cue","margin_baseline","negative","residual"};
        for (const auto& id : {"E25","E3","E5"}) {
            const auto& m=models.at(id);
            const auto count = m.at("weights").size();
            if (m.at("features") != Keys(schema.begin(),schema.begin()+count) ||
                !m.at("k").is_number_unsigned() || !m.at("accept").is_number() ||
                m.at("k")!=models.at("E25").at("k") || m.at("k")<1 || m.at("k")>keys.size()
                || m.at("accept")<0 || m.at("accept")>1)
                throw std::invalid_argument("Invalid Discretio scoring configuration");
        }
        auto backend=[&](const std::string& name){
            return std::make_shared<Retriever>(store,std::map<std::string,std::string>{{"scores",name}});
        };
        auto positive=backend(pos), contrast=backend(neg);
        const auto& config=bundle.at("definitions");
        auto parse=[&](const char* key){
            return std::make_shared<ci::IntentDefinitionSet>(ci::parse_definitions(config.at(key).dump()));
        };
        auto defs=parse("whole");
        auto opposite=std::make_shared<ci::IntentDefinitionSet>(*defs);
        for (auto& record : opposite->records) {
            if (record.pack_id!="scores" || !unique.erase(record.key))
                throw std::invalid_argument("Invalid Discretio record");
            record.examples={bundle.at("negative").at(record.key).get<std::string>()};
        }
        if (!unique.empty()) throw std::invalid_argument("Missing Discretio records");
        whole=std::make_unique<ci::IntentRecognizer>(positive,defs);
        clauses=std::make_unique<ci::IntentRecognizer>(positive,parse("clauses"));
        dialogue=std::make_unique<ci::IntentRecognizer>(positive,parse("dialogue"));
        negative=std::make_unique<ci::IntentRecognizer>(contrast,opposite);
        provision(store,*positive,pos,*defs);
        provision(store,*contrast,neg,*opposite);
    }

    std::set<std::string> baseline(const J&,const std::string&,IntentSession&) const;
    IntentDecisions process(std::string,Phase,IntentSession&) const;
};

// Reproduce E0's clause rules, fallback and dialogue overrides before fusion.
std::set<std::string> Discretio::baseline(const J& sample, const std::string& text,
                                           IntentSession& session) const {
    const auto& h=sample.at("whole");
    auto best=*std::max_element(keys.begin(),keys.end(),[&](auto& a,auto& b){return h.at(a)<h.at(b);});
    std::set<std::string> pairs;
    auto resolve=[&](const State& state){
        auto hits=run(dialogue,text,state).at(0);
        for (const auto& [key,value] : hits.items()) {
            auto pos=key.find('.');
            auto prefix=key.substr(0,pos);
            if (pos!=std::string::npos && (prefix=="direct" || prefix=="rescue" ||
                prefix=="explicit" || prefix=="generated" || prefix=="local" || prefix=="fallback"))
                pairs.insert(key.substr(pos+1));
        }
    };
    auto signals=[&](const J& hits,State& state){
        Features scores;
        std::string winner,single;
        int count=0;
        double peak=-1;
        for (const auto& t : topics) {
            double a=hits.value("ask_"+t,0.),g=hits.value("give_"+t,0.);
            double score=std::max(a,g);
            scores.push_back(score);
            state["evidence."+t]=J(score).dump();
            state["larger."+t]=a>g?"ask":"give";
            if (score>peak) {peak=score; winner=t;}
            if (hits.contains(t)) {++count;single=t;}
        }
        std::sort(scores.rbegin(),scores.rend());
        double gap=scores[0]-scores[1];
        if (count==1) state["single"]=single;
        if (!count) {
            state["winner"]=winner;
            state["best"]=J(peak).dump();
            state["gap"]=J(gap).dump();
        }
        return gap;
    };
    for (const auto& u : sample.at("units")) {
        State state;
        bool semantic=false;
        for (const auto& [k,value] : u.items()) {
            if (std::find(keys.begin(),keys.end(),k)!=keys.end()) semantic=true;
            else state[k]="1";
        }
        state["phase"]=sample.at("phase").get<std::string>();
        state["global"]=h.at(best).dump();
        if (u.contains("ask") || u.contains("statement")) state["strong"]="1";
        if (semantic) signals(u,state);
        resolve(state);
    }
    if (pairs.empty()) {
        State unused;
        resolve({{"fallback",best},{"global",h.at(best).dump()},{"topic_gap",J(signals(h,unused)).dump()}});
    }
    State state;
    for (auto cue : {"ask","block","confirm"}) if (h.contains(cue)) state[cue]="1";
    for (const auto& t : topics)
        if (std::none_of(topics.begin(),topics.end(),[&](auto& o){return t!=o && h.contains(o);}))
            state["compatible."+t]="1";
    if (!session.pending.empty()) state["pending"]=session.pending;
    if (!session.focus.empty()) state["focus"]=session.focus;
    auto hits=run(dialogue,text,state).at(0);
    bool changed=false;
    for (std::string prefix : {"confirm.","answer."}) {
        for (const auto& [key,value] : hits.items())
            if (key.find(prefix)==0) {pairs={key.substr(prefix.size())};changed=true;break;}
        if (changed) break;
    }
    std::set<std::string> pending,focus;
    for (const auto& key : pairs) {
        focus.insert(key.substr(key.find('_')+1));
        if (key.find("ask_")==0) pending.insert(key.substr(4));
    }
    session.pending=pending.size()==1?*pending.begin():"";
    if (!focus.empty()) session.focus=focus.size()==1?*focus.begin():"";
    return pairs;
}

IntentDecisions Discretio::process(std::string text,Phase phase,IntentSession& session) const {
    for (char& c : text) if (c>='A' && c<='Z') c+='a'-'A';
    if (text.find_first_not_of(" \r\n\t")==std::string::npos) return {};
    auto h=run(whole,text).at(0);
    auto neg=run(negative,text).at(0);
    State hints;
    if (std::none_of(topics.begin(),topics.end(),[&](auto& t){return h.contains(t);}))
        hints["no_topic"]="1";
    J sample={{"whole",h},{"negative",neg},{"units",run(clauses,text,hints)},
              {"pending",session.pending},{"focus",session.focus},
              {"phase",phase==Phase::Input?"input":"output"}};
    sample["baseline"]=baseline(sample,text,session);
    auto ranked=keys;
    std::stable_sort(ranked.begin(),ranked.end(),[&](auto& a,auto& b){return h.at(a)>h.at(b);});
    IntentDecisions entries;
    const auto& primary=models.at("E25");
    for (size_t i=0;i<primary.at("k").get<size_t>();++i) {
        auto x=features(sample,ranked,i);
        const auto& key=ranked[i];
        auto other=(key.find("ask_")==0?"give_":"ask_")+key.substr(key.find('_')+1);
        auto j=std::find(ranked.begin(),ranked.end(),other);
        auto y=features(sample,ranked,j-ranked.begin());
        Features z;
        for (size_t idx : {0,1,3,4,5,8,9,11,12,13,14,21,22})
            z.push_back(std::max(x[idx],y[idx]));
        double score=act(x)*topic(z);
        bool recovered=score<primary.at("thresholds").at(key).get<double>();
        if (recovered && !(x[22]>0 && interaction(x)>=models.at("E3").at("accept").get<double>() &&
              pairwise(x)>=models.at("E5").at("accept").get<double>())) continue;
        entries.push_back({pack,key,score,recovered});
    }
    return entries;
}
} // namespace

IntentPipeline make_discretio(memoria::MemoriaStore& store, const memoria::EmbeddingIdentityInfo& identity,
                              const IntentPipelineConfig& cfg,
                              const std::string& output,const std::string& positive) {
    std::ifstream file(cfg.model_path);
    if (!file) throw std::invalid_argument("Cannot open Discretio bundle: "+cfg.model_path);
    const auto bundle = J::parse(file);
    if (bundle.at("embedding_model") != identity.model_id ||
        bundle.at("dimension") != identity.dimension || bundle.at("normalize") != identity.normalize)
        throw std::invalid_argument("Embedding identity incompatible with Discretio bundle");
    auto strategy=std::make_shared<Discretio>(store,bundle,output,positive,cfg.negative_template);
    return [strategy](const auto& text,Phase phase,IntentSession& state){
        return strategy->process(text,phase,state);
    };
}
} // namespace simulacrum::contextus
