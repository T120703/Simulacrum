#pragma once
#include "consilium/behavior.hpp"
#include <atomic>
#include <functional>
#include <mutex>

struct sqlite3;

namespace simulacrum::consilium::behavior::detail {
struct Objects;
struct Drives {
    double curiosity, social, rest;
    bool postpone() const { return rest>=0.8 || curiosity<0.2; }
};

// Persisted keys. Keep numeric IDs stable across restarts.
// Kind 3 is reserved for object evidence in Motivation::refresh.
enum class Signal { Note=0, Conversation=1, Exploration=2, KnowledgeGap=4 };
struct Evidence {
    Signal kind;
    std::string id;
    bool verified;
};
struct DriveTime { int64_t wall_ms, mono_ms; };

// One writer per agent directory. The simulation supplies independent clocks.
class Motivation {
public:
    using Clock = std::function<DriveTime()>;
    Motivation(const std::string& path, const persona::PersonaState&, Clock clock = {});
    ~Motivation();
    Motivation(const Motivation&)=delete;
    Motivation& operator=(const Motivation&)=delete;

    Drives evaluate(const std::vector<Evidence>& events={});
    Drives snapshot();
    void thinking(bool active);
    Objects objects();
    void refresh(std::vector<struct Object>,const std::set<std::string>& pinned);
    void complete(const Json&,int64_t task);
    uint64_t revision() const { return revision_.load(std::memory_order_acquire); }
private:
    std::mutex mutex_;
    Clock clock_;
    sqlite3* db_=nullptr;
    Drives target_, state_;
    DriveTime last_{};
    bool active_=false;
    std::atomic<uint64_t> revision_{1};
    Drives update(const std::vector<Evidence>&);
};
}
