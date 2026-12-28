#include "profile.hpp"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>
#include <stdexcept>

namespace simulacrum::persona {
namespace {
using Time = std::chrono::steady_clock::time_point;
using Seconds = std::chrono::duration<double>;
constexpr double hz = 120;

void check(double value, double low, double high, const char* name) {
    if (!(value >= low && value <= high)) throw std::invalid_argument(name);
}

double norm(const PAD& p) {
    return std::hypot(p[0], p[1], p[2]);
}

struct Aggregate {
    PAD target{};
    double radius = 0, total = 0;

    void add(double level, const PAD& direction) {
        radius = std::max(radius,level);
        total += level;
        for (int k=0; k<3; ++k) target[k] += level * direction[k];
    }

    void integrate(AffectivePoint& point, int sign, double dt, const detail::Temperament& cfg) const {
        auto& p = point.position;
        auto& u = point.velocity;
        const double length = norm(target);
        point.coherence = total > 0 ? std::min(1.,length/total) : 0;
        const double scale = length > 0 ? radius/length : 0;
        const double stiffness = cfg.spring/cfg.mass;
        const double drag = 2*cfg.damping_ratio*std::sqrt(stiffness);
        for (int k=0; k<3; ++k) {
            u[k] += (stiffness*(target[k]*scale-p[k])-drag*u[k])*dt;
            p[k] += u[k]*dt;
        }
        if (sign*p[0] < 0) p[0] = u[0] = 0;
        point.intensity = norm(p);
        if (point.intensity > 1) {
            for (double& x : p) x /= point.intensity;
            point.intensity = 1;
            const double outward = std::max(0.,std::inner_product(p.begin(),p.end(),u.begin(),0.));
            for (int k=0; k<3; ++k) u[k] -= outward*p[k];
        }
    }
};

struct Motion {
    AffectivePoint positive, negative;
};

struct Activation {
    double level = 0;
    double strength = 0;
    Time last{};
    std::uint64_t repeats = 0;
};
} // namespace

struct Persona::Runtime {
    Config cfg;
    std::shared_ptr<const detail::Registry> registry;
    const detail::Profile profile;
    std::vector<Activation> active;
    Time start, anchor, last_read;
    double vigilance;
    Motion motion;
    std::uint64_t frames = 0;
    std::mutex mutex;

    static Config validated(Config cfg) {
        check(cfg.baseline,0,1,"baseline");
        check(cfg.sensitivity,0,2,"sensitivity");
        check(cfg.recovery,.01,.3,"recovery");
        check(cfg.mass,.5,3,"mass");
        check(cfg.spring,4,100,"spring");
        check(cfg.damping_ratio,.15,2,"damping_ratio");
        if (!cfg.clock) throw std::invalid_argument("missing clock");
        return cfg;
    }

    explicit Runtime(Config config)
        : cfg(validated(std::move(config))),
          registry(detail::load(cfg.registry_path.empty() ? std::filesystem::path(PERSONA_DEFAULT_REGISTRY)
                                                          : cfg.registry_path)),
          profile(cfg,*registry), vigilance(profile.baseline) {
        active.resize(registry->entries.size());
        start = anchor = last_read = cfg.clock();
    }

    Time now() {
        const auto time = cfg.clock();
        if (time < last_read) throw std::logic_error("persona clock moved backwards");
        return last_read = time;
    }

    double level(std::size_t i, double elapsed) const {
        return active[i].level * std::exp(-elapsed/profile.responses[i].decay);
    }

    double recovered(double elapsed) const {
        return profile.baseline + (vigilance-profile.baseline)*std::exp(-profile.recovery*elapsed);
    }

    void integrate(Motion& m, double elapsed, double dt) const {
        Aggregate pos, neg;
        for (std::size_t i=0; i<active.size(); ++i) {
            if (!active[i].level) continue;
            const auto& dir = registry->entries[i].direction;
            (dir[0]>0 ? pos : neg).add(level(i,elapsed),dir);
        }
        pos.integrate(m.positive,1,dt,profile.positive);
        neg.integrate(m.negative,-1,dt,profile.negative);
    }

    Motion sample(double elapsed) {
        // Only full frames enter the cache. A partial frame belongs to this
        // snapshot alone, unless a new impulse establishes a new anchor.
        const auto count = static_cast<std::uint64_t>(elapsed*hz);
        while (frames < count) {
            ++frames;
            integrate(motion,frames/hz,1/hz);
            if (motion.positive.intensity == 0 && motion.negative.intensity == 0 &&
                norm(motion.positive.velocity)==0 && norm(motion.negative.velocity)==0 &&
                std::none_of(active.begin(),active.end(),[](const auto& a){ return a.level>0; }))
                frames = count;
        }
        Motion result = motion;
        integrate(result,elapsed,std::max(0.,elapsed-frames/hz));
        return result;
    }
};

Persona::Persona(Config config) : runtime_(std::make_unique<Runtime>(std::move(config))) {}
Persona::~Persona() = default;

void Persona::stimulate(const Stimulus& stimulus) {
    auto& r = *runtime_;
    std::lock_guard<std::mutex> lock(r.mutex);
    std::vector<double> inputs(r.active.size(),-1);
    bool any = false;
    for (const auto& item : stimulus) {
        const auto it = r.registry->index.find(item.id);
        if (it == r.registry->index.end()) throw std::invalid_argument("unknown or abstract: "+item.id);
        check(item.strength,0,1,"stimulus strength");
        auto& input = inputs[it->second];
        if (input >= 0) throw std::invalid_argument("duplicate stimulus: "+item.id);
        input = item.strength;
        any |= input > 0;
    }
    if (!any) return;
    const auto time = r.now();
    const double elapsed = Seconds(time-r.anchor).count();
    r.motion = r.sample(elapsed);
    r.vigilance = r.recovered(elapsed);
    r.frames = 0;
    r.anchor = time;

    double q = 0;
    for (std::size_t i=0; i<inputs.size(); ++i) {
        auto& a = r.active[i];
        a.level = r.level(i,elapsed);
        if (inputs[i] <= 0) continue;
        const auto& d = r.registry->entries[i];
        const bool repeated = a.strength == inputs[i] && Seconds(time-a.last).count() <= d.window;
        a.repeats = repeated ? a.repeats+1 : 0;
        a.last = time;
        a.strength = inputs[i];
        const double h = r.cfg.habituation && d.habituation
            ? d.minimum + (1-d.minimum)*std::exp(-d.rate*a.repeats) : 1;
        const double gain = r.cfg.modulation
            ? std::clamp(1+d.modulation*r.profile.modulation*(r.vigilance-r.profile.baseline),.5,1.5) : 1;
        const double activation = std::min(1.,inputs[i]*gain*h*r.cfg.sensitivity*r.profile.responses[i].sensitivity);
        a.level += (1-a.level)*activation;
        q += d.contribution*activation;
    }
    // One impulse with the original attack/release gains. Recovery runs only
    // on elapsed time and never consumes a fictitious second per call.
    q *= r.profile.sensitivity;
    const double up = r.profile.attack*std::clamp(q,0.,1.);
    const double down = r.profile.release*std::clamp(-q,0.,1.);
    const double destination = q>0 ? 1 : 0;
    r.vigilance += (destination-r.vigilance)*(-std::expm1(-up-down));
}

PersonaState Persona::state() const {
    auto& r = *runtime_;
    std::lock_guard<std::mutex> lock(r.mutex);
    const auto time = r.now();
    const double elapsed = Seconds(time-r.anchor).count();
    const auto m = r.sample(elapsed);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(time-r.start).count();
    EmotionalState result{static_cast<std::uint64_t>(ms),r.registry->revision,
                          m.positive,m.negative,r.recovered(elapsed),{}};
    result.emotions.reserve(r.active.size());
    for (std::size_t i=0; i<r.active.size(); ++i) {
        const auto& d = r.registry->entries[i];
        const double value = r.level(i,elapsed);
        std::string label;
        if (value > 0) {
            label = d.label;
            for (const auto& entry : d.labels) {
                if (entry.first > value) break;
                label = entry.second;
            }
        }
        result.emotions.push_back({d.id,d.family,std::move(label),value});
    }
    return {r.profile.personality,std::move(result)};
}
} // namespace simulacrum::persona
