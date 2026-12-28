// Test-only C++17 scorer. Input is native retrieval and dialogue evidence, never labels.
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>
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

int main(int argc,char** argv) try {
    J models=J::object();
    if(argc>1){std::ifstream in(argv[1]); in>>models;}
    std::map<std::string,Logistic> scorers;
    for(auto& [name,model]:models.items()) scorers.emplace(name,Logistic(model));
    std::map<std::string,Logistic> topics;
    for(auto& [name,model]:models.items())
        if(model.contains("topic_model")) topics.emplace(name,Logistic(model.at("topic_model")));
    std::string line;
    while(std::getline(std::cin,line)){
        auto r=J::parse(line);
        auto start=std::chrono::steady_clock::now();
        auto keys=r.at("keys").get<std::vector<std::string>>();
        auto& h=r.at("whole");
        std::stable_sort(keys.begin(),keys.end(),[&](auto& a,auto& b){return h.at(a)>h.at(b);});
        J result;
        for(size_t i=0;i<keys.size();++i){
            auto x=features(r,keys,i);
            // Aggregate both acts for a shared P(topic) for this utterance.
            Features topic;
            if(!topics.empty() || scorers.empty()){
                auto opposite=(keys[i].find("ask_")==0?"give_":"ask_")+keys[i].substr(keys[i].find('_')+1);
                auto j=std::find(keys.begin(),keys.end(),opposite);
                auto y=features(r,keys,j-keys.begin());
                for(size_t idx:{0,1,3,4,5,8,9,11,12,13,14})
                    topic.push_back(std::max(x[idx],y[idx]));
                if(r.contains("negative")){
                    topic.push_back(std::max(x[21],y[21]));
                    topic.push_back(std::max(x[22],y[22]));
                }
            }
            if(scorers.empty()){
                result["features"].push_back(x);
                result["topic"].push_back(topic);
            }
            for(auto& [name,score]:scorers){
                auto& model=models.at(name);
                double p=0;
                bool apply=true;
                if(model.contains("gate")){
                    const auto& gate=model.at("gate");
                    p=Logistic(gate)(x)*Logistic(gate.at("topic_model"))(topic);
                    apply=std::abs(p-gate.at("center").get<double>())<=gate.at("width").get<double>();
                    result[name]["used_negative"].push_back(apply);
                }
                if(apply){
                    p=score(x);
                    if(topics.count(name)){
                        double t=topics.at(name)(topic);
                        if(model.contains("composition"))
                            p=Logistic(model.at("composition"))({t,p,t*p});
                        else p*=t;
                    }
                }
                result[name]["scores"].push_back(p);
                double threshold=model.at("accept");
                if(model.contains("thresholds"))
                    threshold=model.at("thresholds").at(model.value("per_pair",false) ? keys[i] : keys[i].substr(keys[i].find('_')+1));
                if(model.contains("primary_model"))
                    result[name]["primary_scores"].push_back(Logistic(model.at("primary_model"))(x));
                auto status=i>=model.at("k").get<size_t>()?"excluded":
                    p>=threshold?"accept":
                    !model.contains("thresholds") && p>=model.at("review").get<double>()?"uncertain":"reject";
                result[name]["status"].push_back(status);
            }
        }
        // Apply optional policies only after all supporting scores are available.
        for(auto& [name,model]:models.items()){
            if(!model.contains("policy")) continue;
            auto& out=result.at(name);
            size_t k=model.at("k");
            Features strength;
            for(size_t i=0;i<k;++i)
                strength.push_back(out["scores"][i].get<double>() /
                                   model.at("thresholds").at(keys[i]).get<double>());
            double best=*std::max_element(strength.begin(),strength.end());
            for(size_t i=0;i<k;++i){
                double v=strength[i];
                bool keep=v>=1;
                if(model.at("policy")=="relative"){
                    keep=v>=model.at("floor").get<double>() &&
                         v>=best*model.at("ratio").get<double>() &&
                         best-v<=model.at("gap").get<double>();
                } else if(model.at("policy")=="recover"){
                    keep=keep || (v>=model.at("floor").get<double>() &&
                        result.at("E3").at("status").at(i)=="accept" &&
                        result.at("E5").at("status").at(i)=="accept");
                    if(v<1 && keep && model.contains("filter")){
                        const auto x=features(r,keys,i);
                        const auto& filter=model.at("filter");
                        if(filter=="learned" || filter=="joint" || filter=="conditional"){
                            double probability=Logistic(model.at("classifier"))(x);
                            keep=probability>=model.at("cutoff").get<double>();
                            if(filter=="conditional")
                                keep=x[22]>0 || (keep && x[22]>-model.at("tolerance").get<double>());
                            if(filter=="joint") keep=keep && x[22]>0;
                            out["gate_scores"][keys[i]]=probability;
                        } else if(filter=="negative") keep=x[22]>0;
                        else if(filter=="soft") keep=x[22]>-model.at("tolerance").get<double>();
                        else if(filter=="aggregate"){
                            const auto& extra=r.at("extra").at(keys[i]);
                            double a=x[21], b=extra.at(0), c=extra.at(1);
                            double neg=0;
                            if(model.at("method")=="mean") neg=(a+b+c)/3;
                            else if(model.at("method")=="weighted") neg=(2*a+b+c)/4;
                            else if(model.at("method")=="median"){
                                Features values{a,b,c};
                                std::sort(values.begin(),values.end());
                                neg=values[1];
                            } else throw std::runtime_error("unknown aggregation");
                            keep=x[0]>neg;
                        }
                        else if(filter=="multi"){
                            const auto& extra=r.at("extra").at(keys[i]);
                            keep=x[0]>std::max({x[21],extra.at(0).get<double>(),extra.at(1).get<double>()});
                        }
                        else if(filter=="clause") keep=x[6]>0;
                        else throw std::runtime_error("unknown recovery filter");
                    }
                } else throw std::runtime_error("unknown policy");
                out["status"][i]=keep?"accept":"reject";
            }
        }
        result["keys"]=keys;
        result["us"]=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
        std::cout<<result.dump()<<'\n';
    }
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
