#include "drives.hpp"
#include "activity.hpp"
#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>
#include <unistd.h>

using namespace simulacrum;
using namespace consilium::behavior::detail;
namespace fs=std::filesystem;
constexpr int64_t hour=3600000;
void require(bool b,const char* message) { if (!b) throw std::runtime_error(message); }
double diff(Drives a,Drives b) {
    return std::max({std::abs(a.curiosity-b.curiosity),std::abs(a.social-b.social),std::abs(a.rest-b.rest)});
}
void expect(Drives d,Drives ref) {
    require(diff(d,ref)<1e-10,"unexpected drive state");
}
struct Temp {
    fs::path dir=fs::temp_directory_path()/("sim-m6-"+std::to_string(getpid()));
    Temp(){require(fs::create_directory(dir),"temp");}
    ~Temp(){std::error_code ec;fs::remove_all(dir,ec);}
};

std::vector<Drives> simulate(const persona::PersonaState& p,int64_t step) {
    DriveTime now{0,0};
    Motivation m(":memory:",p,[&]{return now;});
    std::mt19937 rng(606);
    std::vector<Drives> result;
    for (int i=0;i<96;++i) {
        m.thinking(rng()%2);
        const auto end=now.mono_ms+hour/4;
        while(now.mono_ms<end) {
            now.mono_ms=std::min(now.mono_ms+step,end);
            now.wall_ms=now.mono_ms;
            m.evaluate();
        }
        const auto kind=static_cast<Signal>(rng()%3);
        const auto d=m.evaluate({{kind,std::to_string(i),true}});
        require(d.curiosity>=0 && d.curiosity<=1 && d.social>=0 && d.social<=1 &&
                d.rest>=0 && d.rest<=1,"out of bounds");
        result.push_back(d);
    }
    return result;
}
int main() try {
    persona::PersonaState p{};
    p.personality.traits={{"curiosity",0.6},{"warmth",0.75}};
    auto coarse=simulate(p,hour/4);
    double delta=0;
    for(auto step:{60000,10000}) {
        auto run=simulate(p,step);
        for(size_t i=0;i<run.size();++i) delta=std::max(delta,diff(run[i],coarse[i]));
    }
    require(delta<1e-10,"frequency drift");
    std::cout<<"seed=606 hours=24 ticks=10s,60s,900s max_delta="<<delta<<'\n';
    Temp tmp;
    const auto file=(tmp.dir/"drives.sqlite").string();
    DriveTime time{10*hour,0};
    auto clock=[&]{return time;};
    const Evidence note{Signal::Note,"note",true}, chat{Signal::Conversation,"episode",true};
    {
        Motivation m(file,p,clock);
        expect(m.evaluate(),{.6,.75,0});
        expect(m.evaluate({note,note,chat,chat}),{.7,.60,0});
        expect(m.evaluate({{Signal::Exploration,"empty",false}}),{.7,.60,0});
        expect(m.evaluate({{Signal::Exploration,"empty",true}}),{.5,.60,0});
        m.thinking(true);
        time={12*hour,2*hour};
        auto d=m.evaluate();
        expect(d,{.55,.75-.15*std::exp2(-1./3),.9375});
        require(d.postpone(),"fatigue gate");
        m.thinking(false);
        time={13*hour,3*hour};
        d=m.evaluate();
        expect(d,{.6-.05*std::exp2(-.5),.75-.15*std::exp2(-.5),.46875});
        require(!d.postpone(),"idle recovery");
    }
    const Drives saved{.6-.05*std::exp2(-.5),.75-.15*std::exp2(-.5),.46875};
    time={12*hour,0};
    { Motivation m(file,p,clock);expect(m.evaluate({note,chat}),saved); }
    time={25*hour,0};
    {
        Motivation m(file,p,clock);
        expect(m.evaluate({chat,note}),{saved.curiosity,(.75+saved.social)/2,saved.rest/4096});
        for (int i=0;i<12;++i) m.evaluate({{Signal::Exploration,std::to_string(i),true},
                                           {Signal::Conversation,std::to_string(i),true}});
        auto d=m.evaluate();
        require(d.curiosity==0 && d.social==0 && d.postpone(),"lower clamp");
        for (int i=0;i<12;++i) m.evaluate({{Signal::Note,std::to_string(i),true}});
        require(m.evaluate().curiosity==1,"upper clamp");
    }
    p.emotion.negative.intensity=.9;
    Motivation emo(":memory:",p,clock);
    expect(emo.evaluate(),{.6,.75,0});
    const Evidence gap{Signal::KnowledgeGap,"question",true};
    expect(emo.evaluate({gap,gap}),{.7,.75,0});
    require(needs_rest(p),"emotion gate");
    require(!Drives{.2,0,.799}.postpone() && Drives{1,1,.8}.postpone(),"thresholds");
    p.personality.traits={{"curiosity",.25},{"warmth",.40}};
    Motivation low(":memory:",p,clock);
    expect(low.evaluate({note,chat}),{.35,.25,0});
    time.mono_ms+=6*hour;
    expect(low.evaluate(),{.2625,.325,0});
    std::cout<<"PASS bounds, evidence, emotion, offline, rollback, replay\n";
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
