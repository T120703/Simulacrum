#include "objects.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace simulacrum::consilium::behavior::detail {
namespace {
constexpr int64_t hour=3600000;
DriveTime current() {
    using namespace std::chrono;
    return {duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(),
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()};
}

double approach(double initial,double target,int64_t elapsed,int64_t half_life) {
    if (elapsed==0) return initial;
    return std::clamp(target+(initial-target)*std::exp2(-double(elapsed)/half_life),0.,1.);
}
void validate(const Drives& d) {
    for (double v:{d.curiosity,d.social,d.rest})
        if (!(v>=0 && v<=1)) throw std::runtime_error("Invalid Behavior drive");
}
void sql(sqlite3* db,const char* command) {
    if (sqlite3_exec(db,command,nullptr,nullptr,nullptr)!=SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(db));
}
struct Statement {
    sqlite3* db;
    sqlite3_stmt* stmt=nullptr;
    Statement(sqlite3* db,const char* query):db(db) {
        if (sqlite3_prepare_v2(db,query,-1,&stmt,nullptr)!=SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    ~Statement(){ sqlite3_finalize(stmt); }
    void bind(int rc) { if(rc!=SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db)); }
    bool row() {
        int rc=sqlite3_step(stmt);
        if (rc==SQLITE_ROW) return true;
        if (rc!=SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        return false;
    }
};

void save(sqlite3* db,const Drives& d,int64_t wall) {
    validate(d);
    Statement s(db,"INSERT OR REPLACE INTO snapshot(id,curiosity,social,rest,wall_ms) VALUES(1,?,?,?,?)");
    s.bind(sqlite3_bind_double(s.stmt,1,d.curiosity));
    s.bind(sqlite3_bind_double(s.stmt,2,d.social));
    s.bind(sqlite3_bind_double(s.stmt,3,d.rest));
    s.bind(sqlite3_bind_int64(s.stmt,4,wall));
    s.row();
}

bool claim(sqlite3* db,int kind,const std::string& id) {
    Statement s(db,"INSERT OR IGNORE INTO applied(kind,event_id) VALUES(?,?)");
    s.bind(sqlite3_bind_int(s.stmt,1,kind));
    s.bind(sqlite3_bind_text(s.stmt,2,id.data(),int(id.size()),SQLITE_TRANSIENT));
    s.row();
    return sqlite3_changes(db)==1;
}

Objects load_objects(sqlite3* db) {
    Statement q(db,"SELECT payload FROM object_registry WHERE id=1");
    if (!q.row()) return {};
    const auto data=reinterpret_cast<const char*>(sqlite3_column_text(q.stmt,0));
    if (!data) throw std::runtime_error("Invalid Behavior registry");
    auto result=Json::parse(data).get<Objects>();
    if (result.rows.size()>Objects::limit) throw std::runtime_error("Oversized Behavior registry");
    return result;
}

void persist(sqlite3* db,const Objects& objects) {
    Statement q(db,"INSERT OR REPLACE INTO object_registry(id,payload) VALUES(1,?)");
    auto data=Json(objects).dump();
    q.bind(sqlite3_bind_text(q.stmt,1,data.data(),int(data.size()),SQLITE_TRANSIENT));
    q.row();
}
}

Objects Motivation::objects() {
    std::lock_guard lock(mutex_);
    auto result=load_objects(db_);
    result.wall=std::max({result.wall,last_.wall_ms,clock_().wall_ms});
    return result;
}

void Motivation::refresh(std::vector<Object> sources,const std::set<std::string>& pinned) {
    std::lock_guard lock(mutex_);
    sql(db_,"BEGIN IMMEDIATE");
    try {
        auto registry=load_objects(db_);
        registry.sync(std::move(sources),std::max(last_.wall_ms,clock_().wall_ms),pinned,
            [&](const std::string& id) {
                // Namespace 3 keeps replaced or evicted evidence from reappearing.
                return claim(db_,3,id);
            });
        persist(db_,registry);
        sql(db_,"COMMIT");
        revision_.fetch_add(1,std::memory_order_release);
    } catch (...) {
        sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        throw;
    }
}

void Motivation::complete(const Json& checkpoint,int64_t task) {
    std::lock_guard lock(mutex_);
    auto registry=load_objects(db_);
    registry.wall=std::max({registry.wall,last_.wall_ms,clock_().wall_ms});
    if (registry.complete(checkpoint,task)) {
        persist(db_,registry);
        revision_.fetch_add(1,std::memory_order_release);
    }
}

Motivation::Motivation(const std::string& path,const persona::PersonaState& p,Clock clock)
    : clock_(clock ? std::move(clock) : Clock(current)),
      target_{p.personality.traits.at("curiosity"),p.personality.traits.at("warmth"),0},
      state_(target_),last_(clock_()) {
    validate(target_);
    if (last_.wall_ms<0) throw std::runtime_error("Invalid Behavior timestamp");
    try {
        if (sqlite3_open(path.c_str(),&db_)!=SQLITE_OK) throw std::runtime_error("Cannot open Behavior drives");
        sql(db_,"CREATE TABLE IF NOT EXISTS object_registry(id INTEGER PRIMARY KEY CHECK(id=1),payload TEXT NOT NULL);"
                "CREATE TABLE IF NOT EXISTS snapshot(id INTEGER PRIMARY KEY CHECK(id=1),"
                "curiosity REAL NOT NULL,social REAL NOT NULL,rest REAL NOT NULL,wall_ms INTEGER NOT NULL);"
                "CREATE TABLE IF NOT EXISTS applied(kind INTEGER NOT NULL,event_id TEXT NOT NULL,"
                "PRIMARY KEY(kind,event_id)) WITHOUT ROWID;");
        {
            Statement read(db_,"SELECT curiosity,social,rest,wall_ms FROM snapshot WHERE id=1");
            if (read.row()) {
                state_={sqlite3_column_double(read.stmt,0),sqlite3_column_double(read.stmt,1),
                        sqlite3_column_double(read.stmt,2)};
                validate(state_);
                const int64_t saved=sqlite3_column_int64(read.stmt,3);
                if (saved<0) throw std::runtime_error("Invalid Behavior timestamp");
                last_.wall_ms=std::max(saved,last_.wall_ms);
                const auto gap=last_.wall_ms-saved;
                // No curiosity progress or invented activity while offline.
                state_.social=approach(state_.social,target_.social,std::min(gap,6*hour),6*hour);
                state_.rest=approach(state_.rest,0,gap,hour);
            }
        }
        save(db_,state_,last_.wall_ms);
    } catch (...) {
        sqlite3_close(db_);
        throw;
    }
}
Motivation::~Motivation() { sqlite3_close(db_); }

Drives Motivation::evaluate(const std::vector<Evidence>& events) {
    std::lock_guard lock(mutex_);
    return update(events);
}
Drives Motivation::snapshot() {
    std::lock_guard lock(mutex_);
    auto t=clock_();
    t.mono_ms=std::max(last_.mono_ms,t.mono_ms);
    const auto dt=t.mono_ms-last_.mono_ms;
    return {approach(state_.curiosity,target_.curiosity,dt,2*hour),
            approach(state_.social,target_.social,dt,6*hour),
            approach(state_.rest,active_?1.:0.,dt,active_?hour/2:hour)};
}
void Motivation::thinking(bool active) {
    std::lock_guard lock(mutex_);
    update({});
    active_=active;
    revision_.fetch_add(1,std::memory_order_release);
}
Drives Motivation::update(const std::vector<Evidence>& events) {
    auto t=clock_();
    t.mono_ms=std::max(last_.mono_ms,t.mono_ms);
    t.wall_ms=std::max(last_.wall_ms,t.wall_ms);
    const auto dt=t.mono_ms-last_.mono_ms;
    Drives next{approach(state_.curiosity,target_.curiosity,dt,2*hour),
                approach(state_.social,target_.social,dt,6*hour),
                approach(state_.rest,active_?1.:0.,dt,active_?hour/2:hour)};
    sql(db_,"BEGIN IMMEDIATE");
    try {
        for (const auto& e:events) if (e.verified && !e.id.empty() && claim(db_,int(e.kind),e.id)) {
            switch(e.kind) {
                case Signal::KnowledgeGap:
                case Signal::Note: next.curiosity=std::min(1.,next.curiosity+0.10); break;
                case Signal::Conversation: next.social=std::max(0.,next.social-0.15); break;
                case Signal::Exploration: next.curiosity=std::max(0.,next.curiosity-0.20); break;
            }
        }
        save(db_,next,t.wall_ms);
        sql(db_,"COMMIT");
    } catch (...) {
        sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);
        throw;
    }
    last_=t;
    revision_.fetch_add(1,std::memory_order_release);
    return state_=next;
}
}
