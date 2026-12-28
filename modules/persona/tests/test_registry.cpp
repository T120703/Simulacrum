#include "../src/registry.hpp"
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace simulacrum::persona;
using namespace std::chrono_literals;
#define CHECK(expr) do { if (!(expr)) { std::cerr << __LINE__ << ": " #expr "\n"; return 1; } } while (false)

int main() {
    Config cfg;
    const auto dir = std::filesystem::temp_directory_path() /
        ("persona-test-" + std::to_string(std::random_device{}()));
    CHECK(std::filesystem::create_directory(dir));
    cfg.registry_path = dir / "registry.json";
    std::chrono::steady_clock::time_point time{};
    cfg.clock = [&]{return time;};
    auto write = [&](const std::string& rows) {
        std::ofstream(cfg.registry_path) << R"({"schema_version":1,"defaults":{"dynamics":{"sensitivity":0.5}},"emotions":[)"
                                         << rows << "]}";
    };
    write(R"(
        {"id":"child","extends":"parent","pad":{"offset":[0,1,0]},
         "dynamics":{"sensitivity":{"reset":true},"decay_seconds":{"multiply":2}},
         "vigilance":{"contribution":{"add":-0.1}},
         "expression":{"tags":{"remove":["a"],"append":["b"]}}},
        {"id":"root","abstract":true,"pad":{"direction":[-3,0,0]},
         "expression":{"tags":["a"]},"vigilance":{"contribution":0.6}},
        {"id":"parent","extends":"root","dynamics":{"sensitivity":1,"decay_seconds":6},
         "intensity_labels":[{"min":0.4,"label":"alert"}]}
    )");
    auto registry = detail::load(cfg.registry_path);
    CHECK(registry == detail::load(cfg.registry_path));
    const auto& d = registry->entries.at(0);
    CHECK(d.id=="child" && d.family=="root" && d.decay==12 && d.sensitivity==.5);
    CHECK(d.sources.at("vigilance.contribution") == "child");
    CHECK(d.contribution==.5 && d.tags==std::vector<std::string>{"b"});
    CHECK(std::abs(d.direction[1]-std::sqrt(.5))<1e-12);
    Persona p(cfg);
    try { p.stimulate({{"child",.8},{"root",.5}}); CHECK(false); }
    catch (const std::invalid_argument&) {}
    CHECK(p.state().emotion.emotions.size()==2 && p.state().emotion.emotions[0].intensity==0);
    p.stimulate({{"child",.8}});
    auto snapshot=p.state().emotion;
    CHECK(snapshot.emotions[0].intensity_label=="alert" && snapshot.emotions[1].intensity==0);
    CHECK(snapshot.emotions[0].intensity==.4);
    p.stimulate({{"child",.8}});
    CHECK(std::abs(p.state().emotion.emotions[0].intensity-(.4+.6*.4*(.2+.8*std::exp(-.55))))<1e-12);

    // Constant targets reproduce 120 spring steps from pad.html.
    write(R"({"id":"p","pad":{"direction":[4,3,1]},"dynamics":{"sensitivity":1,"decay_seconds":1e30}},
             {"id":"n","pad":{"direction":[-3,3,-3]},"dynamics":{"sensitivity":1,"decay_seconds":1e30}})");
    Persona next(cfg);
    CHECK(p.state().emotion.registry_revision==snapshot.registry_revision);
    CHECK(next.state().emotion.registry_revision!=snapshot.registry_revision);
    next.stimulate({{"p",.8},{"n",.8}});
    time+=1s;
    auto s=next.state().emotion;
    CHECK(std::abs(s.positive.position[0]-.6300544010372174)<1e-11);
    CHECK(std::abs(s.negative.position[0]+.46370748356151076)<1e-11);
    CHECK(std::abs(s.positive.velocity[0]-.003934539326552336)<1e-11);
    CHECK(std::abs(s.negative.velocity[0]+.0028957425376057067)<1e-11);

    for (const auto& rows : {
        R"({"id":"a","extends":"b"},{"id":"b","extends":"a"})",
        R"({"id":"a","extends":"missing"})",
        R"({"id":"a"},{"id":"a"})",
        R"({"id":"a","pad":{"direction":[0,1,0]}})",
        R"({"id":"a","pad":{"direction":[1,0,0]},"dynamics":{"decay_seconds":0}})",
        R"({"id":"a","pad":{"direction":[1,0,0]},"unknown":true})",
        R"({"id":"a","pad":{"direction":[1,0,0]},"intensity_labels":[{"min":2,"label":"x"}]})",
        R"({"id":"a","pad":{"direction":[1,0,0]}},{"id":"b","extends":"a","pad":{"offset":[-2,0,0]}})"
    }) {
        write(rows);
        try { Persona bad(cfg); CHECK(false); }
        catch (const std::invalid_argument&) {}
    }
    std::filesystem::remove(cfg.registry_path);
    std::filesystem::remove(dir);
}
