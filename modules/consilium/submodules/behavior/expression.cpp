#include "consilium/behavior.hpp"
#include <algorithm>
#include <cmath>

namespace simulacrum::consilium::behavior {
namespace {
double unit(double v) { return std::clamp(v,0.,1.); }
double dot(const Json& weights, const Values& values, bool centered=false) {
    double sum=0;
    for (const auto& [id,w] : weights.items()) {
        auto it=values.find(id);
        if (it!=values.end()) sum+=w.get<double>()*(centered ? 2*it->second-1 : it->second);
    }
    return sum;
}
Values regulate(const Json& pattern, const Values& source, Plan& plan) {
    Values result, transfers;
    for (const auto& [key,r] : pattern.at("expression_regulation").items()) {
        const double x=source.at(key), amount=r.value("amount",0.);
        const auto& mode=r.at("mode");
        double y=x;
        if (mode=="attenuate") y=x*(1-amount);
        if (mode=="amplify") y=unit(x*(1+amount));
        if (mode=="simulate") { y=amount; plan.simulated.insert(key); }
        if (mode=="suppress" || mode=="substitute") y=0;
        if (mode=="substitute") transfers[r.at("target").get<std::string>()]+=x;
        result[key]=y;
    }
    for (const auto& [key,x] : transfers)
        result[key]=unit((result.count(key) ? result.at(key) : source.at(key))+x);
    return result;
}
bool same(const std::string& a,const std::string& b) { return !a.empty() && a==b; }
}

Session::Session(const memoria::MemoriaStore& s,const Json& dims,const Json& traits,
                 uint32_t random_seed,double temp)
    :store(s),axes(dims),seed(random_seed),temperature(temp) {
    if (!axes.is_object() || axes.empty() || !std::isfinite(temp) || temp<0)
        throw std::invalid_argument("invalid behavior configuration");
    for (const auto& [key,d] : axes.items()) {
        for (auto field : {"base","attack","release","sensitivity"}) {
            double x=d.at(field).get<double>();
            bool duration=std::string(field)=="attack" || std::string(field)=="release";
            if (!std::isfinite(x) || (duration ? x<=0 : x!=unit(x)))
                throw std::invalid_argument("invalid dimension "+key);
        }
        for (auto field : {"traits","emotion"}) {
            if (!d.at(field).is_object()) throw std::invalid_argument(key);
            for (const auto& w : d.at(field))
                if (!std::isfinite(w.get<double>())) throw std::invalid_argument(key);
        }
    }
    for (const auto& t : traits.at("traits"))
        if (t.at("type")=="descriptive") descriptive.insert(t.at("id").get<std::string>());
}

void Session::express(Plan& p,const persona::PersonaState& state,const std::vector<Json>& patterns) const {
    Values internal;
    for (const auto& e : state.emotion.emotions) internal[e.id]=e.intensity;
    p.expressed=internal;
    if (!patterns.empty()) {
        for (const auto& [id,v] : regulate(patterns.front(),internal,p)) p.expressed[id]=v;
        const Values primary=p.expressed;
        for (size_t i=1;i<patterns.size();++i) {
            double w=p.secondary.at(patterns[i].at("pattern_id").get<std::string>());
            for (const auto& [id,v] : regulate(patterns[i],internal,p))
                p.expressed[id]+=w*(v-primary.at(id));
        }
    }
    const auto& c=p.context;
    double dt=(p.time-time)/1000.;
    bool resume=turn && dt<120 && !c.tags.count("urgent_danger");
    if (resume) {
        p.continuity=.30*same(c.topic,previous.topic)+.20*c.semantic_similarity+
            .20*same(c.intent,previous.intent)+.15*same(c.goal,previous.goal)+.15*c.relation_similarity;
        if (c.interrupted) p.continuity*=.25;
    }
    double shift=0;
    for (const auto& [id,x] : previous_emotion)
        if (p.expressed.count(id)) shift=std::max(shift,std::abs(x-p.expressed.at(id)));
    for (const auto& item : axes.items()) {
        const auto& key = item.key();
        const auto& d = item.value();
        double b=p.baseline[key]=unit(d.at("base").get<double>()+dot(d.at("traits"),state.personality.traits,true));
        double f=dot(d.at("emotion"),p.expressed);
        double target=f>0 ? b+(1-b)*(1-std::exp(-f)) : b*std::exp(f);
        auto constrain=[&](const Json& m,double x) {
            const auto& dimensions=m.at("dimensions");
            if (!dimensions.contains(key)) return x;
            const auto& r=dimensions.at(key);
            return std::clamp(x,r.value("min",0.),r.value("max",1.));
        };
        if (!patterns.empty()) {
            const double base=constrain(patterns.front(),target);
            target=base;
            for (size_t i=1;i<patterns.size();++i)
                target+=p.secondary.at(patterns[i].at("pattern_id").get<std::string>())*
                        (constrain(patterns[i],base)-base);
        }
        bool muted=c.serious() && (key=="teasing" || key=="sarcasm" || key=="playfulness");
        if (muted) target=0;
        p.target[key]=target;
        double x=resume ? last.at(key) : b;
        double tau=d.at(target>x ? "attack":"release").get<double>();
        double alpha=c.voice ? .9 : .35;
        double retention=alpha*std::exp(-dt/tau)+(1-alpha)*std::exp(-1./2);
        double drive=unit(.45*shift+.2*(strategy!=p.strategy)+.35*std::abs(target-x));
        double context=1-d.at("sensitivity").get<double>()*(1-p.continuity);
        double start=resume ? target+(x-target)*retention*context*(1-drive) : target;
        auto sample=[&](double seconds) {
            return muted ? 0. : unit(target+(start-target)*std::exp(-seconds/tau));
        };
        p.opening[key]=sample(0);
        p.main[key]=sample(.75);
        p.closing[key]=sample(1.5);
    }
}

void Session::commit(const Plan& p, Phase delivered) {
    if (p.owner!=this || p.turn!=turn) throw std::logic_error("stale or foreign plan");
    last=delivered==Phase::Closing ? p.closing : delivered==Phase::Main ? p.main : p.opening;
    previous_emotion=p.expressed;
    previous=p.context;
    strategy=p.strategy;
    profile=p.profile;
    time=p.time;
    ++turn;
    for (auto it=cooldowns.begin();it!=cooldowns.end();)
        if (--it->second<=0) it=cooldowns.erase(it); else ++it;
    for (const auto& [key,n] : p.cooldowns) if (n>0) cooldowns[key]=n;
}
}
