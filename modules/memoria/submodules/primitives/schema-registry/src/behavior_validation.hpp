#pragma once
#include "memoria/schema_registry/schema_registry.hpp"
#include <cmath>

namespace simulacrum::memoria::behavior {
inline bool bounded(const Json& v, double low, double high) {
    return v.is_number() && v.get<double>() >= low && v.get<double>() <= high;
}

inline bool condition(const Json& range, double low, double high) {
    if (!range.is_object()) return false;
    for (auto it=range.begin(); it!=range.end(); ++it) {
        const auto& k=it.key();
        const auto& v=it.value();
        if (k=="min" || k=="max") {
            if (!bounded(v,low,high)) return false;
        } else if (k=="weight") {
            if (!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>()<=0) return false;
        } else if (k!="required" || !v.is_boolean()) return false;
    }
    return (range.contains("min") || range.contains("max")) &&
           range.value("min",low)<=range.value("max",high);
}

// The generic object type permits dynamic keys. Limit them to the declared
// trait, emotion, PAD and secondary-pattern maps of the two behavior templates.
inline std::string validate(const CompiledTemplate& t, const MaterializedInput& record) {
    const auto& m=record.metadata;
    const bool exemplar=t.template_id=="behavior.exemplar";
    for (auto it=m.begin(); it!=m.end(); ++it)
        if (!t.metadata_fields.count(it.key())) return "unknown metadata."+it.key();
    for (auto it=record.llm_content.begin(); it!=record.llm_content.end(); ++it)
        if (!t.llm_content_fields.count(it.key())) return "unknown llm_content."+it.key();
    if (m.at("inject_to_llm")!=false || m.at("pinned")!=false)
        return "behavior selection must be manual";
    if (t.template_id=="behavior.pattern") {
        for (const auto& [key,r] : m.at("dimensions").items())
            if (key.empty() || !condition(r,0,1)) return "invalid dimension "+key;
        for (const auto& [key,r] : m.at("expression_regulation").items()) {
            if (key.empty() || !r.is_object() || !r.contains("mode")) return "invalid regulation";
            const auto& mode=r.at("mode");
            if (mode=="substitute") {
                if (!r.contains("target") || !r.at("target").is_string() ||
                    r.at("target")=="" || r.at("target")==key || r.size()!=2) return "invalid substitution";
            } else if (mode=="simulate" || mode=="attenuate" || mode=="amplify") {
                if (r.size()!=2 || !r.contains("amount") || !bounded(r.at("amount"),0,1))
                    return "invalid regulation amount";
            } else if ((mode!="preserve" && mode!="suppress") || r.size()!=1)
                return "invalid regulation mode";
        }
    }
    if (exemplar) {
        for (const auto& [key,v] : m.at("expressed_emotion").items())
            if (key.empty() || !bounded(v,0,1)) return "invalid expressed emotion";
        const auto& secondary=m.at("secondary_patterns");
        for (auto it=secondary.begin(); it!=secondary.end(); ++it) {
            if (it.key().empty() || m.at("primary_pattern")==it.key() ||
                !bounded(it.value(),0,1) || it.value()==0)
                return "invalid secondary_patterns."+it.key();
        }
    }
    const auto& vigilance=m.at("vigilance");
    if (!vigilance.empty() && !condition(vigilance,0,1)) return "invalid vigilance range";
    for (const std::string group : {"personality","emotion","pad"}) {
        const auto& entries=m.at(group);
        for (auto it=entries.begin(); it!=entries.end(); ++it) {
            const auto& key=it.key();
            double low=0;
            if (group=="pad") {
                const auto dot=key.find('.');
                const auto side=key.substr(0,dot);
                const auto axis=key.substr(dot+1);
                if (dot==std::string::npos || (side!="positive" && side!="negative"))
                    return "invalid PAD side "+key;
                if (axis=="pleasure" || axis=="arousal" || axis=="dominance") low=-1;
                else if (axis!="intensity" && axis!="coherence") return "invalid PAD axis "+key;
            }
            const bool point=exemplar && group=="emotion";
            if (key.empty() || !(point ? bounded(it.value(),0,1) : condition(it.value(),low,1)))
                return "invalid "+group+"."+key;
        }
    }
    return {};
}
} // namespace simulacrum::memoria::behavior
