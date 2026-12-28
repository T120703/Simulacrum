#include "persona/persona.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace simulacrum::persona;
using namespace std::chrono_literals;

#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; return 1; } } while (false)

bool near(double a, double b) { return std::abs(a - b) < 1e-11; }
double radius(PAD p) { return std::hypot(p[0], p[1], p[2]); }

int main() {
    std::chrono::steady_clock::time_point now{};
    CHECK(!Persona().state().emotion.emotions.empty());
    Config config;
    config.registry_path = TIMELINE_REGISTRY;
    config.clock = [&]{ return now; };
    Persona model(config), sparse(config);
    const auto initial = model.state().emotion;
    CHECK(initial.timestamp_ms == 0 && initial.vigilance == .25);
    CHECK(initial.emotions.size() == 4);
    for (const auto& e : initial.emotions) CHECK(e.intensity == 0 && e.intensity_label.empty());
    const Stimulus mixed{{"fear",.8},{"anger",.8},{"joy",.8}};
    model.stimulate(mixed);
    sparse.stimulate(mixed);
    const auto first = model.state().emotion;
    CHECK(first.emotions[2].intensity_label == "panic");
    CHECK(first.emotions[3].intensity == .8 && first.emotions[0].intensity == .8);
    CHECK(near(first.negative.coherence,std::sqrt(2./3)));
    CHECK(first.positive.intensity == 0 && first.negative.intensity == 0);
    CHECK(near(first.vigilance,1-.75*std::exp(-.8*(.9+.35-.2)*.8)));
    CHECK(model.state().emotion.vigilance == first.vigilance);

    for (int i=0; i<100; ++i) {
        now += 7ms;
        model.state().emotion;
    }
    now += 303ms;
    const auto moved = model.state().emotion;
    const auto other = sparse.state().emotion;
    CHECK(moved.timestamp_ms == 1003);
    CHECK(moved.positive.position == other.positive.position);
    CHECK(moved.negative.velocity == other.negative.velocity);
    CHECK(moved.positive.position[0] > 0 && moved.negative.position[0] < 0);
    CHECK(near(moved.emotions[2].intensity,.8*std::exp(-1.003/12)));
    CHECK(near(moved.vigilance,.25+(first.vigilance-.25)*std::exp(-.06*1.003)));
    CHECK(first.emotions[2].intensity == .8 && initial.emotions[2].intensity == 0);

    for (const auto& bad : std::vector<Stimulus>{
         {{"joy",1},{"panic",.1}}, {{"joy",1},{"joy",0}}, {{"joy",1},{"fear",1.1}},
         {{"joy",1},{"anger",std::numeric_limits<double>::quiet_NaN()}}}) {
        try { model.stimulate(bad); CHECK(false); }
        catch (const std::invalid_argument&) {}
        CHECK(model.state().emotion.emotions[0].intensity == moved.emotions[0].intensity);
    }

    // Original repeated threat timeline, now evaluated at impulse timestamps.
    Persona story(config);
    for (int t=0; t<100; ++t) {
        if (t>=4 && t<=32 && t%4==0) story.stimulate({{"fear",.65}});
        if (t==40) story.stimulate({{"relief",.85}});
        const auto state = story.state().emotion;
        if (t==32) CHECK(state.vigilance > .5 && state.vigilance < .6);
        if (t==40) CHECK(state.vigilance < .25);
        now += 1s;
    }
    CHECK(std::abs(story.state().emotion.vigilance-.25)<.001);

    config.mass = 0;
    try { Persona invalid(config); CHECK(false); }
    catch (const std::invalid_argument&) {}
    for (double mass : {.5, 3.}) {
        for (double damping : {.15, 2.}) {
            config.mass = mass;
            config.spring = mass == .5 ? 100 : 4;
            config.damping_ratio = damping;
            Persona stress(config);
            for (int t=0; t<500; ++t) {
                stress.stimulate(t%2 ? Stimulus{{"joy",1},{"fear",1}} : Stimulus{{"relief",1},{"anger",1}});
                now += 1s;
                const auto s = stress.state().emotion;
                CHECK(radius(s.positive.position)<=1+1e-12 && s.positive.position[0]>=0);
                CHECK(radius(s.negative.position)<=1+1e-12 && s.negative.position[0]<=0);
                CHECK(s.vigilance>=0 && s.vigilance<=1);
            }
            now += 500s;
            const auto s = stress.state().emotion;
            CHECK(near(s.vigilance,.25));
            CHECK(near(radius(s.positive.position),0) && near(radius(s.negative.position),0));
            CHECK(s.emotions[0].intensity>0 && s.emotions[0].intensity<.001);
        }
    }
}
