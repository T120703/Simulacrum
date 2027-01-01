#include "consilium/behavior.hpp"
#include <algorithm>
#include <cmath>
#include <random>

namespace simulacrum::consilium::behavior {
namespace {
using Record=memoria::MemoryRecord;
struct Mean {
    double total=0, weight=0;
    void add(double x,double w) { if (x>=0) { total+=w*x; weight+=w; } }
    double value() const { return weight ? total/weight : -1; }
};
struct Match {
    const Record* record;
    double relevance, fit, tags, emotion, evidence, affect;
    const Json& meta() const { return record->metadata; }
};
Values coordinates(const persona::EmotionalState& state) {
    Values result;
    auto add=[&](std::string side,const persona::AffectivePoint& p) {
        result[side+"pleasure"]=p.position[0];
        result[side+"arousal"]=p.position[1];
        result[side+"dominance"]=p.position[2];
        result[side+"intensity"]=p.intensity;
        result[side+"coherence"]=p.coherence;
    };
    add("positive.",state.positive);
    add("negative.",state.negative);
    return result;
}
bool tagsMatch(const Json& m,const Context& c) {
    for (const auto& t : m.at("required_tags")) if (!c.tags.count(t.get<std::string>())) return false;
    for (const auto& t : m.at("blocked_tags")) if (c.tags.count(t.get<std::string>())) return false;
    return true;
}
double distance(double x,const Json& r) {
    if (r.is_number()) return std::abs(x-r.get<double>());
    return std::abs(x-std::clamp(x,r.value("min",-1.),r.value("max",1.)));
}
double similarity(double d) { return std::exp(-8*d*d); }

struct Relation {
    double score=-1;
    std::string hint;
};
Relation compatibility(const Json& a,const Json& b,const std::vector<const Record*>& rules) {
    auto matches=[](const Json& rule,const std::string& side,const Json& m) {
        return rule.at(side)==m.at(rule.at(side+"_kind")=="family" ? "family":"pattern_id");
    };
    Relation result;
    std::pair<int,int> best{-1,0};
    for (auto rule : rules) {
        const auto& r=rule->metadata;
        bool forward=matches(r,"source",a) && matches(r,"target",b);
        bool reverse=matches(r,"source",b) && matches(r,"target",a);
        if (!forward && !reverse) continue;
        const auto& kind=r.at("relation");
        if (kind=="excludes") return {0,{}};
        if (!forward && !r.at("symmetric").get<bool>()) continue;
        std::pair<int,int> rank{(r.at("source_kind")=="pattern")+(r.at("target_kind")=="pattern"),
                                r.value("priority",0)};
        double score=kind=="reinforces" ? 1 : kind=="complements" ? .9 : kind=="neutral" ? .5 : .1;
        if (rank>best || (rank==best && score<result.score)) {
            best=rank;
            result={score,rule->llm_content.value("composition_hint","")};
        }
    }
    return result;
}
double conflict(const Json& a,const Json& b) {
    double penalty=0;
    for (const auto& [k,r] : a.at("dimensions").items()) {
        if (!b.at("dimensions").contains(k)) continue;
        const auto& s=b.at("dimensions").at(k);
        penalty=std::max({penalty,r.value("min",0.)-s.value("max",1.),s.value("min",0.)-r.value("max",1.)});
    }
    for (const auto& [k,r] : a.at("expression_regulation").items()) {
        if (!b.at("expression_regulation").contains(k)) continue;
        const auto& other=b.at("expression_regulation").at(k);
        if (r!=other && (r.at("mode")=="suppress" || other.at("mode")=="suppress"))
            penalty=1;
    }
    return penalty;
}
}

Plan Session::preview(const persona::PersonaState& s,const Context& c) const {
    Plan p;
    p.owner=this;
    p.profile=s.personality.profile_id;
    p.context=c;
    p.time=s.emotion.timestamp_ms;
    p.turn=turn;
    if (p.time<time || (turn && p.profile!=profile)) throw std::invalid_argument("session mismatch");
    for (double x : {c.semantic_similarity,c.relation_similarity})
        if (!(x>=0 && x<=1)) throw std::invalid_argument("invalid similarity");

    Values emotion, relevance;
    for (const auto& e : s.emotion.emotions) emotion[e.id]=e.intensity;
    const auto pad=coordinates(s.emotion);
    auto records=store.list_sector("behavior");
    if (!records) throw std::runtime_error(records.error_message);
    if (!c.query.empty()) for (auto type : {"behavior.pattern","behavior.exemplar"}) {
        memoria::SearchQuery query;
        query.sectors={"behavior"};
        query.template_ids={type};
        query.lexical_only=c.lexical_only;
        query.top_k=std::max<size_t>(1,records.value.size());
        const bool vector=!c.query_embedding.empty();
        if (vector) {
            query.allow_lexical_fallback=false;
            query.lexical_only=false;
        }
        auto hits=vector ? store.search(c.query_embedding,query) : store.search(c.query,query);
        if (vector && hits && (hits.value.lexical_only_mode || hits.value.hits.empty()))
            throw std::runtime_error("Indeks embedding tidak tersedia untuk "+std::string(type));
        if (!hits) throw std::runtime_error(hits.error_message);
        for (const auto& hit : hits.value.hits)
            if (hit.record.system.template_id==type && hit.score>0)
                relevance[hit.record.system.memory_id]=query.lexical_only ? 1. : std::min<double>(1,hit.score);
    }
    std::map<std::string,Match> patterns, samples;
    std::vector<const Record*> rules;
    for (const auto& r : records.value) {
        const auto& m=r.metadata;
        const bool rule=r.system.template_id=="behavior.compatibility";
        const bool sample=r.system.template_id=="behavior.exemplar";
        if (!rule && !sample && r.system.template_id!="behavior.pattern") continue;
        if (r.system.lifecycle_status!="active" || m.at("profile_id")!=p.profile ||
            m.at("language")!=c.language) continue;
        const std::string id=rule ? r.system.memory_id : m.at(sample ? "exemplar_id":"pattern_id").get<std::string>();
        auto reject=[&](const char* reason) {
            if (c.explain && !rule) p.trace["rejected"][id]=reason;
        };
        if (!tagsMatch(m,c) || m.value("base_weight",1.)<=0) { reject("Tag atau bobot tidak sesuai"); continue; }
        bool eligible=true;
        auto evaluate=[&](const Json& ranges,const Values& values,bool traits=false) {
            Mean normal, desc;
            for (const auto& [key,range] : ranges.items()) {
                if (!values.count(key)) { eligible=false; continue; }
                double d=distance(values.at(key),range);
                if (d>0 && (rule || (range.is_object() && range.value("required",false)))) eligible=false;
                auto& group=traits && descriptive.count(key) ? desc : normal;
                group.add(similarity(d),range.is_object() ? range.value("weight",1.) : 1.);
            }
            Mean combined;
            combined.add(normal.value(),.35);
            combined.add(desc.value(),.65);
            return combined.value();
        };
        double personality=evaluate(m.at("personality"),s.personality.traits,true);
        double emotions=evaluate(m.at("emotion"),emotion);
        double position=evaluate(m.at("pad"),pad);
        double vigilance=-1;
        const auto& v=m.at("vigilance");
        if (!v.empty()) {
            double d=distance(s.emotion.vigilance,v);
            if (d>0 && (rule || v.value("required",false))) eligible=false;
            vigilance=similarity(d);
        }
        if (!eligible) { reject("Syarat state tidak terpenuhi"); continue; }
        if (rule) { rules.push_back(&r); continue; }
        if (cooldowns.count(sample ? "e/"+id : "s/"+m.at("strategy").get<std::string>())) { reject("Cooldown"); continue; }
        if (!sample) {
            for (const auto& [k,range] : m.at("dimensions").items())
                if (!axes.contains(k) || (c.serious() && (k=="teasing" || k=="sarcasm" || k=="playfulness")
                    && range.value("min",0.)>0)) eligible=false;
            for (const auto& [k,reg] : m.at("expression_regulation").items())
                if (!emotion.count(k) || !emotion.count(reg.value("target",k))) eligible=false;
        }
        if (!eligible) { reject("Dimensi atau regulasi tidak sesuai konteks"); continue; }
        double tags=m.at("situation_tags").empty() ? -1 : 0;
        for (const auto& t : m.at("situation_tags")) if (c.tags.count(t.get<std::string>())) tags=1;
        Mean fit;
        fit.add(emotions,.30);
        fit.add(personality,.25);
        fit.add(position,.10);
        fit.add(vigilance,.05);
        Mean affect;
        affect.add(position,.10);
        affect.add(vigilance,.05);
        affect.add(personality,.25);
        Match match{&r,std::max(tags,relevance[r.system.memory_id]),fit.value(),tags,emotions,
                    fit.weight,affect.value()};
        if (c.explain) p.trace["matches"][id]={
            {"vector",relevance[r.system.memory_id]},{"tags",tags},{"traits",personality},
            {"emotion",emotions},{"pad",position},{"vigilance",vigilance},{"fit",fit.value()}};
        if (!(sample ? samples : patterns).emplace(id,match).second)
            throw std::runtime_error("duplicate behavior id "+id);
    }

    // Expand only direct hits. Recheck role and eligibility against the active catalog.
    Values linked;
    auto expand=[&](const auto& hits,bool outgoing) {
        memoria::GraphQuery query;
        query.relations={memoria::RelationType::Supports};
        query.direction=outgoing ? memoria::TraverseDirection::Outgoing : memoria::TraverseDirection::Incoming;
        query.max_depth=1;
        query.max_nodes=records.value.size();
        for (const auto& [key,hit] : hits) {
            if (hit.relevance<=0) continue;
            auto graph=store.traverse({hit.record->system.memory_id},query);
            if (!graph) throw std::runtime_error(graph.error_message);
            for (const auto& node : graph.value.nodes) {
                const auto& record=node.record;
                const auto& meta=record.metadata;
                if (outgoing) {
                    if (record.system.template_id!="behavior.pattern" ||
                        meta.at("pattern_id")!=hit.meta().at("primary_pattern")) continue;
                    linked[record.system.memory_id]=std::max(linked[record.system.memory_id],.75*hit.relevance);
                } else {
                    if (record.system.template_id!="behavior.exemplar" ||
                        (meta.at("primary_pattern")!=key && !meta.at("secondary_patterns").contains(key))) continue;
                    linked[record.system.memory_id]=std::max(linked[record.system.memory_id],.45*hit.relevance);
                }
            }
        }
    };
    expand(patterns,false);
    expand(samples,true);
    struct Pair { std::string primary, exemplar; double score; };
    std::vector<Pair> pairs;
    for (const auto& [id,e] : samples) {
        const auto& m=e.meta();
        std::string key=m.at("primary_pattern");
        if (!patterns.count(key)) {
            if (c.explain) p.trace["rejected"][id]="Primary tidak tersedia: "+key;
            continue;
        }
        const auto& a=patterns.at(key);
        // Expand direct matches through the exemplar's declared primary link.
        double ar=std::max(a.relevance,linked[a.record->system.memory_id]);
        double er=std::max(e.relevance,linked[e.record->system.memory_id]);
        if (ar<=0 && er<=0) continue;
        Mean primary, exemplar;
        primary.add(ar,.30);
        primary.add(a.fit,a.evidence);
        exemplar.add(er,.50);
        exemplar.add(e.emotion,.30);
        exemplar.add(e.tags,.15);
        Mean affect;
        affect.add(e.affect,1);
        if (!m.at("expressed_emotion").empty()) {
            Plan projection;
            express(projection,s,{a.meta()});
            Mean alignment;
            for (const auto& [k,v] : m.at("expressed_emotion").items())
                if (projection.expressed.count(k)) alignment.add(similarity(distance(projection.expressed.at(k),v)),1);
            affect.add(alignment.value(),1);
        }
        exemplar.add(affect.value(),.05);
        double first=primary.value()*a.meta().value("base_weight",1.);
        double score=std::pow(first,.6)*std::pow(exemplar.value()*m.value("base_weight",1.),.4);
        if (c.explain) p.trace["pairs"][id]={{"primary",key},{"pattern",first},
            {"exemplar",exemplar.value()*m.value("base_weight",1.)},{"score",score},
            {"eligible",first>=.55 && score>=.55},{"pattern_relevance",ar},{"sample_relevance",er}};
        if (first>=.55 && score>=.55) pairs.push_back({key,id,score});
    }
    if (pairs.empty()) { express(p,s,{}); return p; }
    auto chosen=*std::max_element(pairs.begin(),pairs.end(),[](auto& a,auto& b){return a.score<b.score;});
    if (temperature>0) {
        std::vector<double> weights;
        for (const auto& pair : pairs) weights.push_back(std::exp((pair.score-chosen.score)/temperature));
        std::mt19937 rng(seed+turn);
        chosen=pairs[std::discrete_distribution<size_t>(weights.begin(),weights.end())(rng)];
    }
    p.primary=chosen.primary;
    p.exemplar=chosen.exemplar;
    p.score=chosen.score;
    const auto& sample=samples.at(p.exemplar);
    const auto& declared=sample.meta().at("secondary_patterns");
    p.response=sample.record->llm_content.at("response");
    p.cooldowns["e/"+p.exemplar]=sample.meta().value("cooldown_turns",1);
    std::vector<Json> selected;
    auto include=[&](const std::string& id) {
        const auto& match=patterns.at(id);
        selected.push_back(match.meta());
        p.cooldowns["s/"+match.meta().at("strategy").get<std::string>()]=match.meta().value("cooldown_turns",2);
        p.guidance.push_back(match.record->llm_content.at("expression").get<std::string>());
    };
    include(p.primary);
    p.strategy=selected.front().at("strategy");
    while (selected.size()<3) {
        double best=.55;
        std::string next,hint;
        for (const auto& [id,candidate] : patterns) {
            if (id==p.primary || p.secondary.count(id)) continue;
            const auto& m=candidate.meta();
            auto rel=compatibility(selected.front(),m,rules);
            if (rel.score<0 && !declared.contains(id)) {
                if (c.explain) p.trace["secondary"][id]={{"reason","Tanpa relasi"}};
                continue;
            }
            if (rel.score<0) rel.score=.5;
            if (rel.score==0) {
                if (c.explain) p.trace["secondary"][id]={{"reason","Excludes"}};
                continue;
            }
            double penalty=0,coverage=0;
            for (const auto& other : selected) {
                auto mutual=compatibility(other,m,rules);
                if (mutual.score==0) penalty=1;
                else if (mutual.score>0) rel.score=std::min(rel.score,mutual.score);
                penalty=std::max(penalty,conflict(other,m));
            }
            for (const auto& item : m.at("emotion").items()) {
                const auto& k = item.key();
                if (std::none_of(selected.begin(),selected.end(),[&](auto& a){return a.at("emotion").contains(k);}))
                    coverage=std::max(coverage,emotion.at(k));
            }
            double score=(.40*std::max(0.,candidate.fit)+.35*rel.score+.15*declared.value(id,0.)+
                          .10*coverage)*(1-penalty)*m.value("base_weight",1.);
            if (c.explain) p.trace["secondary"][id]={{"score",score},{"compatibility",rel.score},
                {"penalty",penalty},{"coverage",coverage},{"declared",declared.value(id,0.)}};
            if (score>best) { best=score; next=id; hint=rel.hint; }
        }
        if (next.empty()) break;
        include(next);
        p.secondary[next]=best;
        if (!hint.empty()) p.guidance.push_back(hint);
    }
    double total=0;
    for (const auto& [id,w] : p.secondary) total+=w;
    for (auto& [id,w] : p.secondary) w=.35*w/std::max(1.,total);
    express(p,s,selected);
    return p;
}
}
