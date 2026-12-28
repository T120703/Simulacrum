#include "persona/persona.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace simulacrum::persona;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; return 1; } } while (false)

double intensity(const PersonaState& snapshot, const std::string& id) {
    for (const auto& item : snapshot.emotion.emotions)
        if (item.id == id) return item.intensity;
    throw std::logic_error("missing emotion " + id);
}

bool near(double a, double b) { return std::abs(a-b)<1e-11; }

int main() {
    Config cfg;
    std::chrono::steady_clock::time_point time{};
    cfg.clock = [&]{return time;};
    Persona neutral(cfg);
    const auto reference = neutral.state();
    CHECK(reference.personality.profile_id=="default");
    for (const auto* name : {"optimism","curiosity","warmth","patience","courage","caution",
                             "resilience","emotionality","composure","persistence"})
        CHECK(reference.personality.traits.at(name)==.5);
    for (std::string id : {"default","analytical","expressive","stoic","lam"}) {
        cfg.profile_path = fs::path(PROFILE_DIR)/(id+".json");
        Persona p(cfg);
        const auto s = p.state();
        CHECK(s.personality.profile_id==id);
        CHECK(s.emotion.registry_revision==reference.emotion.registry_revision);
        CHECK(s.emotion.emotions.size()==reference.emotion.emotions.size());
        for (const auto& e : s.emotion.emotions) CHECK(e.intensity==0);
        if (id=="lam") {
            CHECK(s.personality.traits.at("curiosity")==.95);
            CHECK(s.personality.traits.at("patience")==.65);
            CHECK(s.personality.traits.at("independence")==.9);
            CHECK(s.personality.traits.at("social_reserve")==.85);
            CHECK(s.personality.traits.at("humility")==.4);
            CHECK(s.personality.traits.at("vulnerability_aversion")==.85);
            const Stimulus input{{"curiosity",.2},{"compassion",.2},{"affection",.2},
                                 {"embarrassment",.2},{"pride",.2},{"trust",.2}};
            // Freeze both clocks for a direct comparison.
            Config base;
            base.clock = cfg.clock;
            Persona comparison(base);
            comparison.stimulate(input);
            p.stimulate(input);
            const auto lam = p.state();
            const auto normal = comparison.state();
            for (const auto* emotion : {"curiosity","compassion","affection","embarrassment","pride"})
                CHECK(intensity(lam,emotion)>intensity(normal,emotion));
            CHECK(intensity(lam,"trust")<intensity(normal,"trust"));
            CHECK(lam.personality.traits==s.personality.traits);
            CHECK(near(s.emotion.vigilance,.25*std::sqrt(2.)));
        }
    }

    const auto dir=fs::temp_directory_path()/("persona-profile-"+std::to_string(std::random_device{}()));
    CHECK(fs::create_directory(dir));
    cfg.profile_path=dir/"child.json";
    cfg.trait_registry_path=dir/"traits.json";
    std::ofstream(cfg.trait_registry_path) << R"({"schema_version":1,"traits":[
        {"id":"new_trait","default":0.5,"effects":[
            {"target":"emotion.joy.sensitivity","coefficient":0.6931471805599453},
            {"target":"positive.decay","coefficient":0.6931471805599453}]},
        {"id":"quiet","default":0.5,"effects":[{"target":"negative.mass","coefficient":0.5}]}
    ]})";
    std::ofstream(dir/"base.json") << R"({"schema_version":1,"id":"base",
        "traits":{"new_trait":1},"temperament":{"positive":{"sensitivity":0.5}},
        "vigilance":{"baseline":0.4,"attack_rate":0.4},
        "family_modifiers":{"joy":{"sensitivity_multiplier":1.5,"decay_multiplier":2}}})";
    std::ofstream(cfg.profile_path) << R"({"schema_version":1,"id":"child","extends":"base",
        "family_modifiers":{"joy":{"sensitivity_multiplier":1.2}},
        "emotion_modifiers":{"joy":{"sensitivity_multiplier":0.5}},
        "temperament":{"negative":{"mass":2}}})";
    Persona child(cfg);
    auto snap=child.state();
    CHECK(snap.personality.traits.at("new_trait")==1 && snap.personality.traits.at("quiet")==.5);
    snap.personality.traits["new_trait"]=0;
    CHECK(child.state().personality.traits.at("new_trait")==1);
    child.stimulate({{"joy",.5},{"fear",.5}});
    CHECK(near(intensity(child.state(),"joy"),.3));
    CHECK(near(child.state().emotion.vigilance,1-.6*std::exp(-.4*(.5*.9-.3*.2))));
    neutral.stimulate({{"joy",.5},{"fear",.5}});
    time+=100ms;
    CHECK(child.state().emotion.negative.intensity < neutral.state().emotion.negative.intensity);
    time+=59900ms;
    CHECK(near(intensity(child.state(),"joy"),.3*std::exp(-1.)));
    CHECK(child.state().personality.traits.at("new_trait")==1);

    std::ofstream(cfg.profile_path) << R"({"schema_version":1,"id":"child","traits":{"new_trait":0}})";
    Persona changed(cfg);
    CHECK(changed.state().personality.profile_revision!=snap.personality.profile_revision);
    CHECK(child.state().personality.profile_revision==snap.personality.profile_revision);
    CHECK(changed.state().personality.traits.at("new_trait")==0);
    for (const auto& extra : {R"("extends":"child")", R"("traits":{"missing":1})",
         R"("traits":{"new_trait":1.01})", R"("vigilance":{"baseline":-1})",
         R"("emotion_modifiers":{"missing":{"decay_multiplier":1}})",
         R"("temperament":{"positive":{"mass":0}})"}) {
        std::ofstream(cfg.profile_path) << R"({"schema_version":1,"id":"child",)" << extra << "}";
        try { Persona invalid(cfg); CHECK(false); }
        catch (const std::invalid_argument&) {}
    }
    // Identical impulses with opposite descriptive values must be indistinguishable
    // in the affective runtime, even after recovery and repeated exposure.
    std::ofstream(cfg.trait_registry_path) << R"({"schema_version":1,"traits":[
        {"id":"reserve","type":"descriptive","default":0.2},
        {"id":"independent","type":"descriptive","default":0.3,"effects":[]},
        {"id":"kind","type":"affective","default":1,"effects":[
           {"target":"emotion.joy.sensitivity","coefficient":0.6931471805599453}]}
    ]})";
    std::ofstream(dir/"base.json") << R"({"schema_version":1,"id":"base","traits":{"reserve":0}})";
    std::ofstream(cfg.profile_path) << R"({"schema_version":1,"id":"child","extends":"base"})";
    Persona low(cfg);
    std::ofstream(cfg.profile_path) << R"({"schema_version":1,"id":"child","extends":"base","traits":{"reserve":1}})";
    Persona high(cfg);
    CHECK(low.state().personality.traits.at("reserve")==0);
    CHECK(high.state().personality.traits.at("reserve")==1);
    CHECK(high.state().personality.traits.at("independent")==.3);
    CHECK(low.state().personality.profile_revision!=high.state().personality.profile_revision);
    for (int i=0; i<3; ++i) {
        const Stimulus input{{"joy",.2},{"fear",.3}};
        low.stimulate(input);
        high.stimulate(input);
        if (i==0) CHECK(near(intensity(high.state(),"joy"),.4));
        time+=1250ms;
        const auto a=low.state().emotion;
        const auto b=high.state().emotion;
        CHECK(a.vigilance==b.vigilance);
        CHECK(a.positive.position==b.positive.position && a.negative.position==b.negative.position);
        CHECK(a.positive.velocity==b.positive.velocity && a.negative.velocity==b.negative.velocity);
        CHECK(a.emotions.size()==b.emotions.size());
        for (std::size_t j=0; j<a.emotions.size(); ++j)
            CHECK(a.emotions[j].intensity==b.emotions[j].intensity);
    }
    cfg.profile_path=fs::path(PROFILE_DIR)/"default.json";
    for (const auto& defs : {
        R"({"id":"x","type":"unknown","default":0.5,"effects":[{"target":"global.mass","coefficient":1}]})",
        R"({"id":"x","type":"affective","default":0.5,"effects":[]})",
        R"({"id":"x","type":"descriptive","default":0.5,"effects":[{"target":"global.mass","coefficient":1}]})",
        R"({"id":"x","type":"descriptive","default":0.5,"effects":{}})",
        R"({"id":"x","default":0.5,"effects":[{"target":"unknown","coefficient":1}]})",
        R"({"id":"x","default":0.5,"effects":[{"target":"global.mass","coefficient":1}]},{"id":"x","default":0,"effects":[]})"
    }) {
        std::ofstream(cfg.trait_registry_path) << R"({"schema_version":1,"traits":[)" << defs << "]}";
        try { Persona invalid(cfg); CHECK(false); }
        catch (const std::invalid_argument&) {}
    }
    for (const auto& file : {"traits.json","child.json","base.json"}) fs::remove(dir/file);
    fs::remove(dir);
}
