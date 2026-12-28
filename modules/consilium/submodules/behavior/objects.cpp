#include "objects.hpp"

namespace simulacrum::consilium::behavior::detail {
namespace {
std::string normalized(const std::string& text) {
    std::string key;
    bool space=false;
    for (unsigned char c:text) {
        if (c==' ' || c=='\n' || c=='\r' || c=='\t') { space=!key.empty(); continue; }
        if (space) key+=' ';
        space=false;
        key+=char(c>='A' && c<='Z' ? c+('a'-'A') : c);
    }
    return key;
}
std::string digest(const std::string& s) {
    return memoria::FingerprintGuard::compute_fnv1a64_hex(s);
}
}
bool Object::dormant(int64_t now) const {
    return now>=created && now-created>=Objects::lifetime;
}
bool Object::closed() const {
    return !desire && fulfilled.at("curiosity")==1 && fulfilled.at("social")==1;
}
double Object::score(Drives d) const {
    // A pending desire is a new local question, not a reversal of the
    // fulfillment already recorded for its parent exploration.
    const double curiosity=desire ? 1 : 1-fulfilled.at("curiosity");
    return salience*(1-habituation)*(d.curiosity*affinity.at("curiosity")*curiosity+
        d.social*affinity.at("social")*(1-fulfilled.at("social")));
}

std::optional<Object> Objects::project(const memoria::MemoryRecord& fact,bool episode) {
    if (!eligible(fact) || fact.system.memory_id.empty() || fact.system.created_at<0 ||
        !fact.llm_content.contains("text") || !fact.llm_content["text"].is_string()) return {};
    auto text=normalized(fact.llm_content["text"].get_ref<const std::string&>());
    if (text.empty()) return {};
    Object o;
    o.memory=fact.system.memory_id;
    o.version=fact.system.record_version;
    o.created=fact.system.created_at;
    o.fingerprint=digest(text);
    o.id="note/"+o.fingerprint;
    const auto end=text.find(']');
    if (text.front()=='[' && end!=std::string::npos && end+1<text.size()) {
        auto topic=normalized(text.substr(1,end-1));
        if (!topic.empty()) o.id="topic/"+digest(topic);
    }
    o.question=text.find('?')!=std::string::npos;
    o.salience=o.question ? 1 : .5;
    o.fulfilled["social"]=episode ? 1 : 0;
    return o;
}

void Objects::sync(std::vector<Object> sources,int64_t now,const std::set<std::string>& pinned,
                   const std::function<bool(const std::string&)>& unseen) {
    wall=std::max(now,wall);
    std::sort(sources.begin(),sources.end(),[](const Object& a,const Object& b){
        return std::tie(a.created,a.memory)>std::tie(b.created,b.memory);
    });
    std::map<std::string,const Object*> live;
    for (const auto& src:sources) live.emplace(src.memory,&src);
    for (auto& [key,o]:rows) {
        auto it=live.find(o.memory);
        if (it==live.end() || it->second->version!=o.version || it->second->fingerprint!=o.fingerprint)
            o.blocked=true;
    }
    for (const auto& src:sources) {
        auto old=rows.find(src.id);
        if (old!=rows.end() && old->second.memory==src.memory) continue;
        auto victim=rows.end();
        if (old==rows.end() && rows.size()>=limit) {
            for (auto it=rows.begin();it!=rows.end();++it) {
                const auto& o=it->second;
                if (pinned.count(o.id) || !(o.dormant(wall) || o.closed())) continue;
                if (victim==rows.end() || o.created<victim->second.created) victim=it;
            }
            if (victim==rows.end() || src.created<victim->second.created) continue;
        }
        if (!unseen(src.memory)) continue;
        if (old!=rows.end()) {
            auto& prior=old->second;
            if (std::tie(src.created,src.memory)<std::tie(prior.created,prior.memory) ||
                (src.fingerprint==prior.fingerprint && !prior.blocked)) continue;
            // A new source for an existing key starts a new evidence generation.
            prior=src;
            continue;
        }
        if (victim!=rows.end()) rows.erase(victim);
        rows.emplace(src.id,src);
    }
}

std::vector<Object> Objects::rank(Drives d) const {
    std::vector<Object> out;
    for (const auto& [key,o]:rows)
        if (!o.blocked && !o.dormant(wall) && !o.closed() && o.score(d)>0) out.push_back(o);
    auto higher=[&](const Object& a,const Object& b){
        return std::make_tuple(a.score(d),a.created,a.memory)>std::make_tuple(b.score(d),b.created,b.memory);
    };
    const auto count=std::min(candidate_limit,out.size());
    std::partial_sort(out.begin(),out.begin()+count,out.end(),higher);
    out.resize(count);
    return out;
}

std::string Objects::batch() const {
    // Independent of rank, completion, and proposals so replay cannot self-trigger.
    Json sources=Json::object();
    for (const auto& [id,o]:rows) if (!o.blocked && !o.dormant(wall))
        sources[id]={o.memory,o.version};
    return digest(sources.dump());
}

bool Objects::matches(const Json& cp) const {
    const auto& refs=cp.at("refs");
    std::set<std::string> matched;
    for (const auto& c:cp.at("candidates")) {
        const auto memory=c.at("id").get<std::string>();
        if (!refs.contains(memory)) continue;
        const auto it=rows.find(c.at("object").get<std::string>());
        if (it==rows.end()) return false;
        const auto& o=it->second;
        if (o.blocked || o.dormant(wall) || o.memory!=memory || refs.at(memory)!=o.version ||
            c.at("version")!=o.version || !matched.insert(memory).second) return false;
    }
    return !matched.empty() && matched.size()==refs.size();
}

bool Objects::complete(const Json& cp,int64_t task) {
    if (task<=0 || !cp.contains("object_batch") || !cp.contains("report") ||
        !matches(cp) || cp.at("refs").size()>2) return false;
    std::vector<Object*> chosen;
    for (const auto& c:cp.at("candidates")) if (cp.at("refs").contains(c.at("id").get<std::string>()))
        chosen.push_back(&rows.at(c.at("object").get<std::string>()));
    for (auto* o:chosen) if (o->activity>=task) return false;
    for (auto* o:chosen) {
        o->activity=task;
        o->peer=chosen.size()==2 ? (chosen[0]==o ? chosen[1] : chosen[0])->id : "";
        ++o->reports;
        o->habituation=o->reports/(o->reports+1.);
        if (cp.contains("drive_event") && cp.at("activity")=="explore" && cp.at("report").at("kind")=="inference") {
            o->fulfilled["curiosity"]=1;
            o->question=false;
            o->desire=0;
        }
        if (cp.value("private_desire",false)) o->desire=task;
        o->salience=o->question || o->desire ? 1 : .5;
    }
    return true;
}

Activity hybrid(const persona::PersonaState& p,const std::vector<Object>& ranked,Drives d,
                int64_t quiet,bool busy,bool ready) {
    if (d.postpone()) return Activity::Rest;
    auto mode=choose(p,ranked.size(),quiet,busy,ready);
    if (mode!=Activity::Rest && (ranked.front().question || ranked.front().desire))
        return Activity::Explore;
    return mode;
}
}
