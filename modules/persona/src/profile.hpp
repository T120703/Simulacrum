#pragma once
#include "registry.hpp"

namespace simulacrum::persona::detail {

struct Temperament {
    double mass, spring, damping_ratio;
    double sensitivity = 1, decay = 1;
};

struct Response {
    double sensitivity = 1, decay = 1;
};

struct Profile {
    PersonalityState personality;
    Temperament positive, negative;
    double baseline, recovery;
    double attack = .8, release = .9, sensitivity = 1, modulation = 1;
    std::vector<Response> responses;

    Profile(const Config& config, const Registry& registry);
};

} // namespace simulacrum::persona::detail
