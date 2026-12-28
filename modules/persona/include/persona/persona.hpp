#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>

namespace simulacrum::persona {

using PAD = std::array<double, 3>;
using Clock = std::function<std::chrono::steady_clock::time_point()>;

struct Config {
    double baseline = 0.25;
    double sensitivity = 1.0;
    double recovery = 0.06;
    double mass = 1.0;
    double spring = 36.0;
    double damping_ratio = 0.85;
    bool modulation = true;
    bool habituation = true;
    std::filesystem::path registry_path; // Empty selects the project registry.
    Clock clock = std::chrono::steady_clock::now;
    std::filesystem::path trait_registry_path;
    std::filesystem::path profile_path;
};

struct EmotionStimulus {
    std::string id;
    double strength;
};
using Stimulus = std::vector<EmotionStimulus>;

struct EmotionStatus {
    std::string id, family, intensity_label;
    double intensity;
};

struct AffectivePoint {
    PAD position{}, velocity{};
    double intensity = 0;
    double coherence = 0;
};

struct EmotionalState {
    std::uint64_t timestamp_ms; // elapsed session time
    std::uint64_t registry_revision;
    AffectivePoint positive, negative;
    double vigilance;
    std::vector<EmotionStatus> emotions;
};

struct PersonalityState {
    std::string profile_id;
    std::uint64_t profile_revision;
    std::map<std::string, double> traits;
};

struct PersonaState {
    PersonalityState personality;
    EmotionalState emotion;
};

class Persona {
public:
    explicit Persona(Config config = {});
    ~Persona();
    void stimulate(const Stimulus& stimulus);
    PersonaState state() const;

private:
    struct Runtime;
    std::unique_ptr<Runtime> runtime_;
};

} // namespace simulacrum::persona
