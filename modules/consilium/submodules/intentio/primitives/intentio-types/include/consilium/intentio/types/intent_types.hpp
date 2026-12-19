#pragma once
#include <cmath>
#include <cstddef>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::consilium::intentio {
struct SystemState {
    std::map<std::string,std::string> data;
    void set(const std::string& k,const std::string& v){ data[k]=v; }
    void set(const std::string& k,const char* v){ data[k]=v ? v : ""; }
    void set(const std::string& k,int v){ data[k]=std::to_string(v); }
    void set(const std::string& k,bool v){ data[k]=v ? "true" : "false"; }
    bool has(const std::string& k) const { return data.count(k)!=0; }
    std::string get_string(const std::string& k,const std::string& fallback="") const { auto i=data.find(k);return i==data.end()?fallback:i->second; }
    int get_int(const std::string& k,int fallback=0) const { try {auto v=get_string(k);size_t n=0;int x=std::stoi(v,&n);return n==v.size()?x:fallback;}catch(...){return fallback;} }
};
struct IntentQuery { std::string text; SystemState state; int top_k=0; };
struct Unit { size_t index=0; std::string text; SystemState state; };
enum class IntentStatus { Success, Disabled, NotReady, Error };
enum class MatchSource { Deterministic, Lexical, Semantic, Hybrid, Rule };
struct IntentMatch {
    std::string key,pack_id; float score=0,threshold=0; bool accepted=false;
    size_t unit_index=0; int depth=0; std::string lane; std::map<std::string,std::string> metadata; MatchSource source=MatchSource::Rule;
};
struct UnitResult { Unit unit; SystemState state; std::vector<IntentMatch> matches; };
struct IntentResult {
    IntentStatus status=IntentStatus::Success; std::string error_message;
    std::vector<UnitResult> units; std::vector<IntentMatch> matches; SystemState state;
    size_t active_count=0; std::vector<std::string> active_names,active_groups;
    bool has_active_intents() const {return active_count!=0;}
    bool ok() const {return status==IntentStatus::Success;}
};
enum class EmittedKind { Reply,Goal,Action,Maintenance,Custom,Directive };
struct EmittedIntention {
    std::string emitted_id,rule_name,intent_key,parent_emitted_id;
    EmittedKind kind=EmittedKind::Reply; size_t unit_order=0,sequence_order=0;
    std::string summary,topic_id,target_ref,profile,target,directive;
    float urgency=0.5f,importance=0.5f,social_expectation=0.5f,confidence=0;
    std::map<std::string,std::string> params,metadata;
    std::vector<std::string> depends_on;
};
struct EmissionBatch { std::vector<std::string> errors; std::vector<EmittedIntention> intentions; bool empty() const {return intentions.empty();} };
}
