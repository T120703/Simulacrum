#include "profile.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>

namespace simulacrum::persona::detail {
namespace {
using Json = nlohmann::json;
using Path = std::filesystem::path;
const Path config_dir = PERSONA_CONFIG_DIR;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

void fields(const Json& object, std::initializer_list<std::string> keys) {
    require(object.is_object(), "expected object");
    for (const auto& item : object.items())
        require(std::find(keys.begin(),keys.end(),item.key()) != keys.end(),
                "unknown field " + item.key());
}

double number(const Json& value, const std::string& field, double low, double high) {
    require(value.is_number(), "expected number for " + field);
    const double x = value.get<double>();
    require(x >= low && x <= high, "out of range: " + field);
    return x;
}

Json read(const Path& path) {
    std::ifstream stream(path);
    if (!stream) throw std::runtime_error("cannot read " + path.string());
    auto doc = Json::parse(stream);
    require(doc.at("schema_version")==1, "unsupported schema_version in " + path.string());
    return doc;
}

std::string id(const Json& value) {
    auto name = value.get<std::string>();
    require(!name.empty() && name.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string::npos,
        "invalid id: " + name);
    return name;
}

// Reject nulls before merge_patch so a child cannot silently delete inherited fields.
void validate(const Json& doc) {
    fields(doc, {"schema_version","id","extends","traits","temperament",
                 "vigilance","family_modifiers","emotion_modifiers"});
    const auto traits = doc.value("traits",Json::object());
    require(traits.is_object(), "expected traits object");
    for (const auto& item : traits.items()) number(item.value(),item.key(),0,1);
    const auto temp = doc.value("temperament",Json::object());
    fields(temp, {"positive","negative"});
    for (const auto& side : temp.items()) {
        fields(side.value(), {"mass","spring","damping_ratio","sensitivity","decay_multiplier"});
        for (const auto& item : side.value().items()) {
            const auto& k = item.key();
            if (k=="mass") number(item.value(),k,.5,3);
            else if (k=="spring") number(item.value(),k,4,100);
            else if (k=="damping_ratio") number(item.value(),k,.15,2);
            else number(item.value(),k,k=="sensitivity" ? 0 : .01,10);
        }
    }
    auto v = doc.value("vigilance",Json::object());
    fields(v, {"baseline","recovery_rate","attack_rate","release_rate","sensitivity","modulation_gain"});
    for (const auto& item : v.items()) {
        const auto& k = item.key();
        if (k=="baseline") number(item.value(),k,0,1);
        else if (k=="recovery_rate") number(item.value(),k,.01,.3);
        else number(item.value(),k,0,10);
    }
    for (const auto* key : {"family_modifiers","emotion_modifiers"}) {
        const auto group = doc.value(key,Json::object());
        require(group.is_object(),key);
        for (const auto& mod : group.items()) {
            fields(mod.value(), {"sensitivity_multiplier","decay_multiplier"});
            for (const auto& item : mod.value().items())
                number(item.value(),item.key(),item.key()=="decay_multiplier" ? .01 : 0,10);
        }
    }
}

Json resolve(Path path) {
    std::vector<Json> chain;
    std::set<std::string> seen;
    std::string expected;
    while (true) {
        auto doc = read(path);
        validate(doc);
        auto name = id(doc.at("id"));
        require(expected.empty() || name==expected, "parent id mismatch: " + expected);
        require(seen.insert(name).second, "profile cycle: " + name);
        chain.push_back(doc);
        if (!doc.contains("extends")) break;
        expected = id(doc.at("extends"));
        path = path.parent_path() / (expected + ".json");
    }
    Json result = Json::object();
    for (auto it=chain.rbegin(); it!=chain.rend(); ++it) result.merge_patch(*it);
    result.erase("extends");
    return result;
}

using Targets = std::map<std::string,std::vector<double*>>;
void bind_side(Targets& targets, Temperament& side, const std::string& prefix) {
    for (auto scope : {prefix,std::string("global.")}) {
        targets[scope+"mass"].push_back(&side.mass);
        targets[scope+"spring"].push_back(&side.spring);
        targets[scope+"damping_ratio"].push_back(&side.damping_ratio);
        targets[scope+"sensitivity"].push_back(&side.sensitivity);
        targets[scope+"decay"].push_back(&side.decay);
    }
}

void multiply(Targets& targets, const std::string& key, double factor, bool optional=false) {
    auto it = targets.find(key);
    if (it==targets.end()) {
        const bool selector = key.rfind("family.",0)==0 || key.rfind("emotion.",0)==0;
        const auto suffix = key.substr(key.rfind('.')+1);
        require(optional && selector && std::count(key.begin(),key.end(),'.')==2 &&
                (suffix=="sensitivity" || suffix=="decay"), "unknown target " + key);
        return;
    }
    for (auto* value : it->second) {
        *value *= factor;
        require(std::isfinite(*value), "overflow for " + key);
    }
}

void override_side(Temperament& side, const Json& object) {
    side.mass = object.value("mass",std::clamp(side.mass,.5,3.));
    side.spring = object.value("spring",std::clamp(side.spring,4.,100.));
    side.damping_ratio = object.value("damping_ratio",std::clamp(side.damping_ratio,.15,2.));
    side.sensitivity *= object.value("sensitivity",1.);
    side.decay *= object.value("decay_multiplier",1.);
}
} // namespace

Profile::Profile(const Config& cfg, const Registry& registry)
    : positive{cfg.mass,cfg.spring,cfg.damping_ratio}, negative(positive),
      baseline(cfg.baseline), recovery(cfg.recovery), responses(registry.entries.size()) {
    const auto profile = cfg.profile_path.empty() ? config_dir/"profiles/default.json" : cfg.profile_path;
    const auto traits = cfg.trait_registry_path.empty() ? config_dir/"traits.json" : cfg.trait_registry_path;
    try {
        auto doc = resolve(profile);
        const auto defs = read(traits);
        fields(defs, {"schema_version","traits"});
        require(defs.at("traits").is_array() && !defs.at("traits").empty(), "expected nonempty trait array");
        personality.profile_id = doc.at("id").get<std::string>();
        Targets targets;
        bind_side(targets,positive,"positive.");
        bind_side(targets,negative,"negative.");
        targets["vigilance.baseline"] = {&baseline};
        targets["vigilance.recovery_rate"] = {&recovery};
        targets["vigilance.attack_rate"] = {&attack};
        targets["vigilance.release_rate"] = {&release};
        targets["vigilance.modulation_gain"] = {&modulation};
        targets["vigilance.sensitivity"] = {&sensitivity};
        for (std::size_t i=0; i<responses.size(); ++i) {
            const auto& d = registry.entries[i];
            for (const auto& scope : {"family."+d.family+".","emotion."+d.id+"."}) {
                targets[scope+"sensitivity"].push_back(&responses[i].sensitivity);
                targets[scope+"decay"].push_back(&responses[i].decay);
            }
        }

        const auto values = doc.value("traits",Json::object());
        for (const auto& trait : defs.at("traits")) {
            fields(trait, {"id","type","default","effects"});
            const auto name = id(trait.at("id"));
            const double base = number(trait.at("default"),name,0,1);
            const double value = values.value(name,base);
            require(personality.traits.emplace(name,value).second, "duplicate trait " + name);
            // Legacy definitions without a type always used affective effects.
            const auto type = trait.value("type",std::string("affective"));
            if (type == "descriptive") {
                require(!trait.contains("effects") ||
                        (trait.at("effects").is_array() && trait.at("effects").empty()),
                        "descriptive trait cannot have effects: " + name);
                continue;
            }
            require(type == "affective", "unknown trait type for " + name);
            const auto& effects = trait.at("effects");
            require(effects.is_array() && !effects.empty(), "missing effects for " + name);
            for (const auto& effect : effects) {
                fields(effect, {"target","coefficient","optional"});
                const auto key = effect.at("target").get<std::string>();
                const double k = number(effect.at("coefficient"),key,-10,10);
                multiply(targets,key,std::exp(k*(2*value-1)),effect.value("optional",false));
            }
        }
        for (const auto& item : values.items())
            require(personality.traits.count(item.key()),"unknown trait " + item.key());

        auto temp = doc.value("temperament",Json::object());
        override_side(positive,temp.value("positive",Json::object()));
        override_side(negative,temp.value("negative",Json::object()));
        auto v = doc.value("vigilance",Json::object());
        baseline = v.value("baseline",std::clamp(baseline,0.,1.));
        recovery = v.value("recovery_rate",std::clamp(recovery,.01,.3));
        attack = v.value("attack_rate",std::min(attack,10.));
        release = v.value("release_rate",std::min(release,10.));
        sensitivity = v.value("sensitivity",std::min(sensitivity,10.));
        modulation = v.value("modulation_gain",std::min(modulation,10.));

        for (const std::string scope : {"family","emotion"}) {
            auto group = doc.value(scope+"_modifiers",Json::object());
            for (const auto& item : group.items()) {
                const auto prefix = scope+"."+item.key()+".";
                multiply(targets,prefix+"sensitivity",item.value().value("sensitivity_multiplier",1.));
                multiply(targets,prefix+"decay",item.value().value("decay_multiplier",1.));
            }
        }
        for (std::size_t i=0; i<responses.size(); ++i) {
            auto& out = responses[i];
            const auto& d = registry.entries[i];
            const auto& side = d.direction[0]>0 ? positive : negative;
            out.sensitivity = d.sensitivity * std::min(4.,out.sensitivity*side.sensitivity);
            out.decay = d.decay * std::clamp(out.decay*side.decay,.01,100.);
            require(std::isfinite(out.sensitivity) && std::isfinite(out.decay) && out.decay>0,
                    "invalid effective parameters for " + d.id);
        }

        auto& revision = personality.profile_revision;
        revision = 14695981039346656037ULL;
        for (unsigned char c : Json::array({doc,defs}).dump())
            revision = (revision ^ c)*1099511628211ULL;
    } catch (const Json::exception& e) {
        throw std::invalid_argument(profile.string()+" / "+traits.string()+": "+e.what());
    }
}
} // namespace simulacrum::persona::detail
