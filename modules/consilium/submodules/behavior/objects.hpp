#pragma once
#include "drives.hpp"
#include "activity.hpp"

namespace simulacrum::consilium::behavior::detail {
struct Object {
    std::string id, memory, fingerprint;
    uint64_t version=0;
    int64_t created=0, activity=0, desire=0;
    std::string peer;
    bool blocked=false, question=false;
    unsigned reports=0;
    double salience=.5, habituation=0;
    Values affinity{{"curiosity",1},{"social",.5}};
    Values fulfilled{{"curiosity",0},{"social",0}};

    bool dormant(int64_t now) const;
    bool closed() const;
    double score(Drives drives) const;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Object,id,memory,fingerprint,version,created,activity,
        desire,peer,blocked,question,reports,salience,habituation,affinity,fulfilled)
};

struct Objects {
    static constexpr size_t limit=256;
    static constexpr int64_t lifetime=86400000;
    std::map<std::string,Object> rows;
    int64_t wall=0;
    // Build a privacy-preserving projection. A null result is ineligible.
    static std::optional<Object> project(const memoria::MemoryRecord&,bool episode);
    void sync(std::vector<Object> sources,int64_t now,const std::set<std::string>& pinned,
              const std::function<bool(const std::string&)>& unseen);
    std::vector<Object> rank(Drives) const;
    std::string batch() const;
    bool matches(const Json& checkpoint) const;
    bool complete(const Json& checkpoint,int64_t task);
    NLOHMANN_DEFINE_TYPE_INTRUSIVE(Objects,rows,wall)
};

Activity hybrid(const persona::PersonaState&,const std::vector<Object>&,Drives,int64_t,bool,bool);
}
