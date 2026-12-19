#pragma once
#include "consilium/intentio/types/intent_definition.hpp"
#include <cstddef>
#include <functional>
#include <utility>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
namespace simulacrum::consilium::intentio {
class EmbeddingAdapter {
public:
 using Ptr=std::shared_ptr<EmbeddingAdapter>;virtual ~EmbeddingAdapter()=default;
 virtual bool initialize(const std::string&)=0;virtual bool ready() const=0;
 virtual int dimension() const=0;virtual std::string identity_fingerprint() const=0;
 virtual std::vector<float> embed(const std::string&)=0;
};
class CallbackEmbeddingAdapter final : public EmbeddingAdapter {
public:
 using Embed=std::function<std::vector<float>(const std::string&)>;
 CallbackEmbeddingAdapter(int dimension,std::string fingerprint,Embed embed)
   :dimension_(dimension),fingerprint_(std::move(fingerprint)),embed_(std::move(embed)){}
 bool initialize(const std::string&) override {return ready();}
 bool ready() const override {return dimension_>0&&static_cast<bool>(embed_);}
 int dimension() const override {return dimension_;}
 std::string identity_fingerprint() const override {return fingerprint_;}
 std::vector<float> embed(const std::string& text) override {return embed_?embed_(text):std::vector<float>{};}
private:
 int dimension_;std::string fingerprint_;Embed embed_;
};
class RerankerAdapter {
public:
 virtual ~RerankerAdapter()=default;
 virtual std::vector<IntentMatch> rerank(const std::string&,std::vector<IntentMatch>)=0;
};
struct SearchRequest {
 std::string text,pack_id; GateMode mode=GateMode::Hybrid; ScoringConfig scoring;
 std::optional<bool> semantic_fallback{};
};
class IIntentRetriever {
public:
 virtual ~IIntentRetriever()=default;
 virtual void upsert_group(const IntentPackConfig&,const std::vector<IntentRecord>&)=0;
 virtual void remove_group(const std::string&)=0;
 virtual void pin_group(const std::string&)=0;
 virtual void unpin_group(const std::string&)=0;
 virtual std::vector<IntentMatch> search(const SearchRequest&) const=0;
 virtual bool ready() const=0;
 virtual void invalidate_cache()=0;
 virtual void check_budget(const std::string&,size_t) const {}
 virtual void protect_group(const std::string&){throw std::logic_error("read-only mounts unsupported");}
};
class InMemoryIntentRetriever final : public IIntentRetriever {
public:
 explicit InMemoryIntentRetriever(EmbeddingAdapter::Ptr adapter=nullptr,IntentioConfig config={},std::shared_ptr<RerankerAdapter> reranker=nullptr);
 void upsert_group(const IntentPackConfig&,const std::vector<IntentRecord>&) override;
 void remove_group(const std::string&) override;
 void pin_group(const std::string&) override;
 void unpin_group(const std::string&) override;
 std::vector<IntentMatch> search(const SearchRequest&) const override;
 bool ready() const override {return true;}
 void invalidate_cache() override;
 void protect_group(const std::string&) override;
 size_t cached_queries() const;
 size_t open_groups() const;
 size_t resident_bytes() const;
private:
 struct Group {IntentPackConfig config;std::vector<IntentRecord> records;std::string backing;bool pinned=false;size_t bytes=0;size_t tick=0;};
 EmbeddingAdapter::Ptr adapter_;IntentioConfig config_;std::shared_ptr<RerankerAdapter> reranker_;
 mutable std::mutex mutex_;mutable std::map<std::string,Group> groups_;mutable std::set<std::string> open_;
 mutable std::map<std::string,std::pair<std::vector<IntentMatch>,size_t>> cache_;
 mutable size_t tick_=0; mutable std::string fingerprint_;
 size_t bytes_locked() const;
 void trim_locked() const;
};
}
