#include "consilium/intentio/recognizer/intent_recognizer.hpp"
#include <algorithm>
#include <set>
#include <list>
#include <tuple>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
std::string join(const std::set<std::string>& items){std::string out;for(const auto& x:items){if(!out.empty())out+=",";out+=x;}return out;}
void refresh(SystemState& s,const ActivationMap& active, IntentResult* result=nullptr){std::set<std::string> names,groups;for(const auto& [key,a]:active)if(a.accepted){names.insert(key);groups.insert(a.group);}s.set("intent.active_count",static_cast<int>(names.size()));s.set("intent.active_names",join(names));s.set("intent.active_groups",join(groups));
 if(result){
    result->active_count=names.size();
    result->active_names.assign(names.begin(),names.end());
    result->active_groups.assign(groups.begin(),groups.end());
 }
}
}
std::vector<ProceduralStep> ProceduralStepStream::consume(bool final){
 std::vector<ProceduralStep> out;
 // Numbered steps begin at a line boundary. Keep the final step until another
 // boundary arrives or the caller flushes the stream.
 auto marker=[&](size_t pos)->size_t{
   size_t i=pos;while(i<buffer_.size()&&buffer_[i]>='0'&&buffer_[i]<='9')++i;
   if(i==pos||i+1>=buffer_.size()||buffer_[i]!='.'||buffer_[i+1]!=' ')return 0;
   return i+2-pos;
 };
 while(!buffer_.empty()){
   size_t start=0;while(start<buffer_.size()&&buffer_[start]=='\n')++start;
   auto prefix=marker(start);
   size_t end=buffer_.find('\n',start);
   while(end!=std::string::npos&&!marker(end+1))end=buffer_.find('\n',end+1);
   if(end==std::string::npos&&!final)break;
   size_t stop=end==std::string::npos?buffer_.size():end;
   auto text=buffer_.substr(start+prefix,stop-start-prefix);
   if(!text.empty())out.push_back({text,order_++});
   if(end==std::string::npos){buffer_.clear();break;}
   buffer_.erase(0,end+1);
 }
 return out;
}
std::vector<ProceduralStep> ProceduralStepStream::push(const std::string& delta){buffer_+=delta;return consume(false);}
std::vector<ProceduralStep> ProceduralStepStream::flush(){return consume(true);}
void ProceduralStepStream::reset(){buffer_.clear();order_=0;}
IntentRecognizer::IntentRecognizer(std::shared_ptr<IIntentRetriever> r,std::shared_ptr<const IntentDefinitionSet> d):retriever_(std::move(r)),defs_(std::move(d)){if(!defs_||!retriever_)throw std::invalid_argument("recognizer needs definitions and retriever");validate_links(*defs_);}
std::vector<Unit> IntentRecognizer::split(const IntentQuery& q) const {
 const auto& c=defs_->config.split;
 if(!c.enabled||q.text.empty())return {{0,q.text,q.state}};
 std::vector<Unit> units;size_t start=0;
 auto append=[&](std::string text){
   auto left=text.find_first_not_of(" \t\r\n");
   if(left==std::string::npos)return;
   auto right=text.find_last_not_of(" \t\r\n");text=text.substr(left,right-left+1);
   if(c.strip_leading)for(const auto& connector:c.connectors)
     if(text.compare(0,connector.size(),connector)==0 &&
       (text.size()==connector.size()||text[connector.size()]==' ')){
       text.erase(0,connector.size());auto p=text.find_first_not_of(" \t");text=p==std::string::npos?"":text.substr(p);break;
     }
   if(text.size()>=c.min_clause_chars)units.push_back({units.size(),text,q.state});
 };
 while(start<q.text.size()){
   if(units.size()+1==c.max_units){append(q.text.substr(start));break;}
   size_t pos=std::string::npos,len=0;
   auto find=[&](const std::string& d,bool word){auto at=q.text.find(d,start);
     while(word&&at!=std::string::npos&&((at>0&&q.text[at-1]!=' ')||
       (at+d.size()<q.text.size()&&q.text[at+d.size()]!=' ')))at=q.text.find(d,at+d.size());
     if(!d.empty()&&at!=std::string::npos&&(pos==std::string::npos||at<pos)){pos=at;len=d.size();}
   };
   for(const auto& d:c.delimiters)find(d,false);
   for(const auto& d:c.connectors)if(!d.empty())find(d,true);
   append(q.text.substr(start,pos==std::string::npos?std::string::npos:pos-start));
   if(pos==std::string::npos)break;
   start=pos+len;
 }
 if(units.empty())units.push_back({0,q.text,q.state});
 return units;
}
namespace {
struct Candidate {
    IntentMatch match;
    const StateTrigger* guard;
    const StateTrigger* derived;
};

void evaluate_candidates(std::vector<Candidate>& pending, const SystemState& state,
                         ActivationMap local, std::vector<IntentMatch>& newly){
    // Resolve positive and negative references only after their producers settle.
    auto waiting=[&](const StateTrigger* trigger,const Candidate& owner){
        if(!trigger)return false;
        for(const auto& condition:trigger->conditions){
            for(const auto& candidate:pending){
                if(condition.source==ConditionSource::Intent&&candidate.match.key==condition.key)return true;
                if(condition.source==ConditionSource::Group && &candidate!=&owner&&
                   candidate.match.pack_id==condition.key)return true;
            }
        }
        return false;
    };
    while(!pending.empty()){
        bool advanced=false;
        for(auto it=pending.begin();it!=pending.end();){
            if(waiting(it->guard,*it)||waiting(it->derived,*it)){++it;continue;}
            auto& m=it->match;
            if(it->guard&&!evaluate_trigger(*it->guard,state,local))m.accepted=false;
            if(it->derived&&!evaluate_trigger(*it->derived,state,local))m.accepted=false;
            if(m.accepted){
                auto& current=local[m.key];
                if(!current.accepted||current.score<m.score)current={true,m.score,m.pack_id};
            }
            if(!it->derived||m.accepted)newly.push_back(std::move(m));
            it=pending.erase(it);
            advanced=true;
        }
        if(!advanced)throw std::logic_error("cyclic guard or derived dependency");
    }
}

// A frame is local to one process() call. Never retain vector results across
// model switches or repeat a cache hit for a pack with cold residency.
class FrameCache {
    using Key=std::tuple<std::string,std::string,GateMode,float,float,size_t,bool>;
    using Row=std::pair<Key,std::vector<IntentMatch>>;
    std::list<Row> rows;
public:
    std::vector<IntentMatch> search(const IIntentRetriever& store,const SearchRequest& request,
                                    size_t limit){
        if(!limit||request.mode==GateMode::Semantic||request.mode==GateMode::Hybrid)
            return store.search(request);
        const auto& scoring=request.scoring;
        Key key{request.pack_id,request.text,request.mode,scoring.threshold,scoring.min_margin,
                scoring.top_k,scoring.use_reranker};
        auto hit=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.first==key;});
        if(hit!=rows.end()){
            rows.splice(rows.begin(),rows,hit);
            return rows.front().second;
        }
        auto result=store.search(request);
        rows.emplace_front(std::move(key),result);
        if(rows.size()>limit)rows.pop_back();
        return result;
    }
};

void evaluate_gate(FrameCache& frame,const GateConfig& g, const IntentDefinitionSet& defs,
                   const IIntentRetriever& retriever, const SystemState& state,
                   const ActivationMap& snapshot, UnitResult& ur, int top_k,
                   std::vector<IntentMatch>& newly){
 const auto& u=ur.unit;
 const int depth=g.depth;
 std::vector<Candidate> pending;
 for(const auto& id:g.packs){
 const auto p=std::find_if(defs.packs.begin(),defs.packs.end(),[&](const auto& x){return x.pack_id==id;});
 if(p==defs.packs.end()||!evaluate_trigger(p->guards,state,snapshot))continue;
 for(const auto& [key,val]:p->cues)if(!ur.state.has(key)&&!val.empty()&&u.text.find(val)!=std::string::npos)ur.state.set(key,val);
 if(g.mode!=GateMode::TriggerOnly){
 SearchRequest request{u.text,id,g.mode,g.scoring};
 request.semantic_fallback=defs.config.semantic_fallback;
 request.scoring.threshold=p->defaults.threshold.value_or(g.scoring.threshold);
 request.scoring.min_margin=p->defaults.min_margin.value_or(g.scoring.min_margin);
 if(top_k>0)request.scoring.top_k=static_cast<size_t>(top_k);
 auto matches=frame.search(retriever,request,p->residency==Residency::Cold?0:defs.config.frame_cache_size);
 for(auto& m:matches){m.unit_index=u.index;m.depth=depth;m.lane=g.lane;
 auto guard=p->intent_guards.find(m.key);
 pending.push_back({std::move(m),guard==p->intent_guards.end()?nullptr:&guard->second,nullptr});
 }
 }
 for(const auto& d:p->derived){
    auto guard=p->intent_guards.find(d.key);
    IntentMatch m;
    m.key=d.key;m.pack_id=id;m.score=1;m.accepted=true;
    m.depth=depth;m.lane=g.lane;m.unit_index=u.index;m.metadata=d.metadata;
    pending.push_back({std::move(m),guard==p->intent_guards.end()?nullptr:&guard->second,&d.when});
 }
 }
 std::vector<IntentMatch> local;
 evaluate_candidates(pending,state,snapshot,local);
 std::stable_sort(local.begin(),local.end(),[](const auto& a,const auto& b){
    return a.score!=b.score?a.score>b.score:a.key<b.key;
 });
 const auto limit=top_k>0?static_cast<size_t>(top_k):g.scoring.top_k;
 size_t rejected=0;
 for(auto& match:local)if(match.accepted||rejected++<limit)newly.push_back(std::move(match));
}

void merge_depth(std::vector<IntentMatch>& newly, const IntentDefinitionSet& defs,
                 UnitResult& ur, ActivationMap& act){
 std::sort(newly.begin(),newly.end(),[](const auto& a,const auto& b){if(a.lane!=b.lane)return a.lane<b.lane;if(a.score!=b.score)return a.score>b.score;return a.key<b.key;});for(const auto& m:newly){ur.matches.push_back(m);if(m.accepted){auto& current=act[m.key];if(!current.accepted||current.score<m.score)current={true,m.score,m.pack_id};}}
 refresh(ur.state,act);for(const auto& m:newly)if(m.accepted){auto p=std::find_if(defs.packs.begin(),defs.packs.end(),[&](const auto& x){return x.pack_id==m.pack_id;});if(p!=defs.packs.end()){auto e=p->enrich.find(m.key);if(e!=p->enrich.end())for(const auto& [k,v]:e->second)if(!ur.state.has(k))ur.state.set(k,v);}}
 }
}
IntentResult IntentRecognizer::process(const IntentQuery& q) const {
 IntentResult result;result.state=q.state;result.state.set("intent.active_count",0);result.state.set("intent.active_names","");result.state.set("intent.active_groups","");if(!enabled()){result.status=IntentStatus::Disabled;return result;}if(!retriever_->ready()){result.status=IntentStatus::NotReady;return result;}
 FrameCache frame;
 auto units=split(q);std::vector<GateConfig> gates=defs_->config.gates;std::sort(gates.begin(),gates.end(),[](const auto& a,const auto& b){if(a.depth!=b.depth)return a.depth<b.depth;return a.lane<b.lane;});
 for(const auto& u:units){UnitResult ur;ur.unit=u;ur.state=u.state;ActivationMap act;refresh(ur.state,act);
 for(int depth=0;depth<defs_->config.max_depths;++depth){auto snapshot=act;auto state=ur.state;std::vector<IntentMatch> newly;
 for(const auto& g:gates){
 if(g.depth!=depth||!evaluate_trigger(g.when,state,snapshot))continue;
 evaluate_gate(frame,g,*defs_,*retriever_,state,snapshot,ur,q.top_k,newly);
 }
 merge_depth(newly,*defs_,ur,act);
 }
 if(defs_->config.emit_diagnostics)ur.state.set("intent.match_count",std::to_string(ur.matches.size()));
 ur.unit.state=ur.state;
 result.matches.insert(result.matches.end(),ur.matches.begin(),ur.matches.end());result.units.push_back(std::move(ur));}
 ActivationMap combined;
 for(const auto& match:result.matches)if(match.accepted)
    combined[match.key]={true,match.score,match.pack_id};
 if(defs_->config.emit_diagnostics)result.state.set("intent.match_count",std::to_string(result.matches.size()));
 refresh(result.state,combined,&result);
 return result;
}
}
