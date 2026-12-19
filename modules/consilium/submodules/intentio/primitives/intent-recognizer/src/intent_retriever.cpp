#include <fstream>
#include <sstream>
#include <cstdint>
#include <iterator>
#include "consilium/intentio/recognizer/match_scoring.hpp"
#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
namespace simulacrum::consilium::intentio {
namespace {
std::string lower(std::string s){for(char& c:s)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return s;}
std::vector<float> embedding(EmbeddingAdapter& a,const std::string& text,const CalibrationConfig& c,bool query){std::string prefix=query?c.query_prefix:c.example_prefix;auto at=prefix.find("{text}");if(at!=std::string::npos)prefix.replace(at,6,text);else prefix+=text;auto v=a.embed(prefix);if(c.mrl_dimension&&v.size()>c.mrl_dimension)v.resize(c.mrl_dimension);for(auto& x:v)if(!std::isfinite(x))x=0;return v;}
float lexical(const std::string& text,const IntentRecord& r){auto q=lower(text);float best=0;for(const auto& p:r.patterns)if(!p.empty()&&q.find(lower(p))!=std::string::npos)best=1;for(const auto& p:r.examples)if(!p.empty()&&q.find(lower(p))!=std::string::npos)best=1;for(const auto& p:r.negative_examples)if(!p.empty()&&q.find(lower(p))!=std::string::npos)return 0;return best;}
}
InMemoryIntentRetriever::InMemoryIntentRetriever(EmbeddingAdapter::Ptr a,IntentioConfig c,std::shared_ptr<RerankerAdapter> reranker):adapter_(std::move(a)),config_(std::move(c)),reranker_(std::move(reranker)),fingerprint_(adapter_?adapter_->identity_fingerprint():""){}
namespace {
std::vector<IntentRecord> decode_pack(const std::string& data,const IntentPackConfig& pack){
    auto records=parse_pack_records(data,pack.pack_id);
    if(!pack.intent_keys.empty()){
        std::set<std::string> expected(pack.intent_keys.begin(),pack.intent_keys.end());
        for(const auto& row:records)if(!expected.erase(row.key))
            throw std::runtime_error("unexpected intent in pack "+pack.pack_id+": "+row.key);
        if(!expected.empty())throw std::runtime_error("missing intent in pack "+pack.pack_id+": "+*expected.begin());
    }
    return records;
}
// Charge retained capacities rather than the JSON wire size. Small-string
// buffers are already part of the object. Reserve tree links and alignment.
size_t heap_string(const std::string& text){
    const auto ptr=reinterpret_cast<uintptr_t>(text.data());
    const auto base=reinterpret_cast<uintptr_t>(&text);
    return ptr>=base && ptr-base<sizeof(text)?0:text.capacity()+1;
}
size_t strings_bytes(const std::vector<std::string>& strings){
    size_t bytes=strings.capacity()*sizeof(std::string);
    for(const auto& value:strings)bytes+=heap_string(value);
    return bytes;
}
size_t metadata_bytes(const std::map<std::string,std::string>& metadata){
    size_t bytes=0;
    for(const auto& entry:metadata)
        bytes+=sizeof(entry)+4*sizeof(void*)+heap_string(entry.first)+heap_string(entry.second);
    return bytes;
}
size_t records_bytes(const std::vector<IntentRecord>& rows){
    size_t bytes=rows.capacity()*sizeof(IntentRecord);
    for(const auto& row:rows)
        bytes+=heap_string(row.key)+heap_string(row.pack_id)+strings_bytes(row.patterns)+
               strings_bytes(row.examples)+strings_bytes(row.negative_examples)+metadata_bytes(row.metadata);
    return bytes;
}
size_t matches_bytes(const std::vector<IntentMatch>& matches){
    size_t bytes=matches.capacity()*sizeof(IntentMatch);
    for(const auto& m:matches)
        bytes+=heap_string(m.key)+heap_string(m.pack_id)+heap_string(m.lane)+metadata_bytes(m.metadata);
    return bytes;
}
std::string read_pack(const std::string& path){
    std::ifstream file(path,std::ios::binary);
    if(!file)throw std::runtime_error("cannot load pack "+path);
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
}
void InMemoryIntentRetriever::upsert_group(const IntentPackConfig& p,const std::vector<IntentRecord>& rows){
    if(p.pack_id.empty())throw std::invalid_argument("empty pack");
    Group g;
    g.config=p;
    g.pinned=p.residency==Residency::PinnedRam;
    if(!p.file_backed)g.backing=serialize_pack_records(rows,p.pack_id);
    if(g.pinned){
        auto data=p.file_backed?read_pack(p.storage):g.backing;
        g.records=decode_pack(data,p);
        g.bytes=records_bytes(g.records);
        if(p.ram_budget_bytes&&g.bytes>p.ram_budget_bytes)throw std::length_error("pack budget exceeded");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto old=groups_.find(p.pack_id);
    if(old!=groups_.end()&&old->second.config.read_only)throw std::logic_error("read-only pack");
    {
        size_t bytes=g.bytes+heap_string(g.backing),count=g.pinned?1:0;
        for(const auto& [id,other]:groups_)if(id!=p.pack_id){
            bytes+=heap_string(other.backing);
            if(other.pinned){bytes+=other.bytes;++count;}
        }
        if(bytes>config_.ram_budget_bytes||count>config_.max_open_packs)throw std::length_error("pinned pack budget exceeded");
    }
    groups_[p.pack_id]=std::move(g);
    cache_.clear();
    open_.erase(p.pack_id);
    if(p.residency==Residency::PinnedRam)open_.insert(p.pack_id);
    trim_locked();
}
void InMemoryIntentRetriever::protect_group(const std::string& id){
 std::lock_guard<std::mutex> lock(mutex_);
 groups_.at(id).config.read_only=true;
}
void InMemoryIntentRetriever::remove_group(const std::string& id){
    std::lock_guard<std::mutex> lock(mutex_);
    auto it=groups_.find(id);
    if(it!=groups_.end()&&it->second.config.read_only)throw std::logic_error("read-only pack");
    groups_.erase(id);open_.erase(id);cache_.clear();
}
void InMemoryIntentRetriever::pin_group(const std::string& id){std::lock_guard<std::mutex> lock(mutex_);auto it=groups_.find(id);if(it==groups_.end())throw std::invalid_argument("unknown pack");auto& group=it->second;
 if(group.pinned)return;
 auto data=group.config.file_backed?read_pack(group.config.storage):group.backing;
 auto rows=decode_pack(data,group.config);
 const auto footprint=records_bytes(rows);
 size_t bytes=footprint,count=1;
 for(const auto& entry:groups_){
    bytes+=heap_string(entry.second.backing);
    if(entry.second.pinned){bytes+=entry.second.bytes;++count;}
 }
 if(bytes>config_.ram_budget_bytes||count>config_.max_open_packs||
    (group.config.ram_budget_bytes&&footprint>group.config.ram_budget_bytes))
    throw std::length_error("pinned pack budget exceeded");
 group.records=std::move(rows);
 group.bytes=footprint;group.pinned=true;open_.insert(id);trim_locked();}
void InMemoryIntentRetriever::unpin_group(const std::string& id){std::lock_guard<std::mutex> lock(mutex_);auto it=groups_.find(id);if(it==groups_.end())throw std::invalid_argument("unknown pack");it->second.pinned=false;
 if(it->second.config.residency==Residency::Cold){
    open_.erase(id);
    std::vector<IntentRecord>().swap(it->second.records);
    it->second.bytes=0;
 }
 trim_locked();}
void InMemoryIntentRetriever::invalidate_cache(){
 std::lock_guard<std::mutex> lock(mutex_);
 cache_.clear();
 for(auto& [id,group]:groups_)if(group.config.file_backed&&!group.pinned){
   open_.erase(id);
   std::vector<IntentRecord>().swap(group.records);
   group.bytes=0;
 }
}
size_t InMemoryIntentRetriever::cached_queries() const {std::lock_guard<std::mutex> lock(mutex_);return cache_.size();}
size_t InMemoryIntentRetriever::open_groups() const {std::lock_guard<std::mutex> lock(mutex_);return open_.size();}
template<class Entry>
static size_t cache_bytes(const Entry& entry){
    return sizeof(entry)+4*sizeof(void*)+heap_string(entry.first)+matches_bytes(entry.second.first);
}
size_t InMemoryIntentRetriever::bytes_locked() const {
    size_t bytes=0;
    for(const auto& entry:groups_)bytes+=heap_string(entry.second.backing)+entry.second.bytes;
    for(const auto& entry:cache_)
        bytes+=cache_bytes(entry);
    return bytes;
}
size_t InMemoryIntentRetriever::resident_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bytes_locked();
}
void InMemoryIntentRetriever::trim_locked() const {
    while(!cache_.empty()&&(cache_.size()>config_.query_cache_size||bytes_locked()>config_.ram_budget_bytes)){
        auto oldest=std::min_element(cache_.begin(),cache_.end(),[](const auto& a,const auto& b){
            return a.second.second<b.second.second;
        });
        cache_.erase(oldest);
    }
    while(open_.size()>config_.max_open_packs||bytes_locked()>config_.ram_budget_bytes){
        auto oldest=open_.end();
        for(auto it=open_.begin();it!=open_.end();++it)
            if(!groups_.at(*it).pinned&&(oldest==open_.end()||groups_.at(*it).tick<groups_.at(*oldest).tick))oldest=it;
        if(oldest==open_.end())throw std::length_error("resident pack budget exceeded");
        auto& victim=groups_.at(*oldest);
        std::vector<IntentRecord>().swap(victim.records);
        victim.bytes=0;
        open_.erase(oldest);
    }
}
std::vector<IntentMatch> InMemoryIntentRetriever::search(const SearchRequest& request) const {
 std::lock_guard<std::mutex> lock(mutex_);auto it=groups_.find(request.pack_id);if(it==groups_.end())return {};
 auto& group=it->second;group.tick=++tick_;
 auto current_fingerprint=adapter_?adapter_->identity_fingerprint():"";
 if(fingerprint_.empty())fingerprint_=current_fingerprint;
 bool fingerprint_ok=config_.embedding.fingerprint_policy!="strict"||fingerprint_.empty()||fingerprint_==current_fingerprint;
 if(fingerprint_!=current_fingerprint&&config_.embedding.fingerprint_policy!="strict"){
 if(config_.embedding.fingerprint_policy=="refresh")cache_.clear();
 fingerprint_=current_fingerprint;
 }
 const auto prefix=std::to_string(request.pack_id.size())+":"+request.pack_id;
 const bool fallback=request.mode==GateMode::Semantic
    ?request.semantic_fallback.value_or(config_.semantic_fallback.value_or(config_.lexical_fallback))
    :config_.lexical_fallback;
 std::ostringstream key;
 key<<prefix<<fallback<<(adapter_&&adapter_->ready())<<" "<<static_cast<int>(request.mode)<<" "
    <<std::hexfloat<<request.scoring.threshold<<" "<<request.scoring.min_margin<<" "
    <<request.scoring.top_k<<" "<<request.scoring.use_reranker<<" "
    <<request.text.size()<<":"<<request.text<<current_fingerprint;
 const auto ck=key.str();
 auto cached=cache_.find(ck);
 if(cached!=cache_.end()){
    cached->second.second=++tick_;
    return cached->second.first;
 }
 std::vector<IntentRecord> transient;
 const auto* records=&group.records;
 if(!open_.count(request.pack_id)){
    auto data=group.config.file_backed?read_pack(group.config.storage):group.backing;
    transient=decode_pack(data,group.config);
    records=&transient;
    const size_t footprint=records_bytes(transient);
    if(group.config.residency!=Residency::Cold && footprint<=config_.ram_budget_bytes &&
       (!group.config.ram_budget_bytes||footprint<=group.config.ram_budget_bytes)){
        group.bytes=footprint;
        open_.insert(request.pack_id);
        trim_locked();
        if(open_.count(request.pack_id)){group.records=std::move(transient);records=&group.records;}
    }
 }
 bool vector_mode=request.mode==GateMode::Semantic||request.mode==GateMode::Hybrid;bool can_vector=vector_mode&&fingerprint_ok&&adapter_&&adapter_->ready();std::vector<float> q,center;if(can_vector){q=embedding(*adapter_,request.text,config_.embedding,true);if(config_.embedding.centering&&!config_.embedding.background_examples.empty()){for(const auto& s:config_.embedding.background_examples){auto v=embedding(*adapter_,s,config_.embedding,false);if(center.empty())center.assign(v.size(),0);if(v.size()!=center.size())continue;for(size_t n=0;n<v.size();++n)center[n]+=v[n]/static_cast<float>(config_.embedding.background_examples.size());}}}
 if(q.empty())can_vector=false;
 std::vector<IntentMatch> out;for(const auto& r:*records){float l=lexical(request.text,r);float v=0;if(can_vector&&!q.empty()){for(const auto& example:r.examples){auto proto=embedding(*adapter_,example,config_.embedding,false);v=std::max(v,detail::cosine(q,proto,center));}for(const auto& negative:r.negative_examples){auto proto=embedding(*adapter_,negative,config_.embedding,false);v=std::max(0.f,v-detail::cosine(q,proto,center));}}
 float s=0;switch(request.mode){case GateMode::Deterministic:s=0;for(const auto& pattern:r.patterns)if(lower(request.text)==lower(pattern))s=1;break;case GateMode::Lexical:s=l;break;case GateMode::Semantic:s=can_vector?v:(fallback?l:0);break;case GateMode::Hybrid:s=can_vector?std::max(l,v):(fallback?l:0);break;case GateMode::TriggerOnly:break;}if(!std::isfinite(s))s=0;IntentMatch m;m.source=request.mode==GateMode::Deterministic?MatchSource::Deterministic:request.mode==GateMode::Lexical?MatchSource::Lexical:request.mode==GateMode::Semantic?MatchSource::Semantic:MatchSource::Hybrid;if(vector_mode&&!can_vector&&fallback)m.source=MatchSource::Lexical;m.key=r.key;m.pack_id=r.pack_id;m.score=s;m.threshold=r.threshold.value_or(request.scoring.threshold);m.metadata=r.metadata;out.push_back(std::move(m));}
 if(request.scoring.use_reranker&&reranker_)out=reranker_->rerank(request.text,std::move(out));
 detail::finalize_matches(out,request.scoring);
 if(vector_mode&&can_vector&&adapter_->identity_fingerprint()!=current_fingerprint){
    cache_.clear();
    throw std::runtime_error("embedding model changed during intent search");
 }
 if(config_.query_cache_size && group.config.residency!=Residency::Cold && open_.count(request.pack_id)){
    cache_[ck]={out,++tick_};
    if(group.config.ram_budget_bytes){
        size_t used=group.bytes;
        for(auto i=cache_.lower_bound(prefix);i!=cache_.end()&&i->first.compare(0,prefix.size(),prefix)==0;++i)
            used+=cache_bytes(*i);
        if(used>group.config.ram_budget_bytes)cache_.erase(ck);
    }
    trim_locked();
 }
 return out;
}
}
