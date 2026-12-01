#include "llama-seed/core/intent_classifier.hpp"
#include <cmath>
#include <algorithm>
#include <fstream>

namespace llamaseed {

IntentClassifier::IntentClassifier(std::shared_ptr<EmbeddingProvider> provider)
    : provider_(std::move(provider)) {}

void IntentClassifier::register_intent(const std::string& key, const std::vector<std::string>& examples) {
    if (!provider_ || !provider_->is_ready() || examples.empty()) return;
    auto prototype = compute_prototype(examples);
    if (prototype.empty()) return;
    intent_prototypes_[key] = std::move(prototype);
}

void IntentClassifier::unregister_intent(const std::string& key) { intent_prototypes_.erase(key); }
void IntentClassifier::clear_intents() { intent_prototypes_.clear(); }

std::vector<std::string> IntentClassifier::list_intents() const {
    std::vector<std::string> keys;
    keys.reserve(intent_prototypes_.size());
    for (const auto& [k,_] : intent_prototypes_) keys.push_back(k);
    return keys;
}

bool IntentClassifier::has_intent(const std::string& key) const { return intent_prototypes_.find(key)!=intent_prototypes_.end(); }

std::vector<IntentMatch> IntentClassifier::search(const std::string& query, int top_k) {
    std::vector<IntentMatch> results;
    if (!provider_ || !provider_->is_ready() || intent_prototypes_.empty()) return results;
    auto qe = provider_->embed(query);
    if (qe.empty()) return results;
    for (const auto& [key, proto] : intent_prototypes_) results.push_back({key, cosine_similarity(qe, proto)});
    std::sort(results.begin(), results.end(), std::greater<IntentMatch>());
    if ((int)results.size() > top_k) results.resize(top_k);
    return results;
}

bool IntentClassifier::save(const std::string& path) const {
    std::ofstream out(path, std::ios::binary); if(!out) return false;
    size_t count=intent_prototypes_.size(); out.write(reinterpret_cast<const char*>(&count),sizeof(count));
    for (const auto& [key,prototype] : intent_prototypes_) {
        size_t kl=key.size(); out.write(reinterpret_cast<const char*>(&kl),sizeof(kl)); out.write(key.data(),kl);
        size_t vs=prototype.size(); out.write(reinterpret_cast<const char*>(&vs),sizeof(vs)); out.write(reinterpret_cast<const char*>(prototype.data()), vs*sizeof(float));
    }
    return true;
}

bool IntentClassifier::load(const std::string& path) {
    std::ifstream in(path, std::ios::binary); if(!in) return false;
    intent_prototypes_.clear();
    size_t count; in.read(reinterpret_cast<char*>(&count),sizeof(count));
    for (size_t i=0;i<count;++i) {
        size_t kl; in.read(reinterpret_cast<char*>(&kl),sizeof(kl));
        std::string key(kl,'\0'); in.read(key.data(),kl);
        size_t vs; in.read(reinterpret_cast<char*>(&vs),sizeof(vs));
        std::vector<float> proto(vs); in.read(reinterpret_cast<char*>(proto.data()), vs*sizeof(float));
        intent_prototypes_[key]=std::move(proto);
    }
    return true;
}

size_t IntentClassifier::intent_count() const { return intent_prototypes_.size(); }
bool IntentClassifier::empty() const { return intent_prototypes_.empty(); }

std::vector<float> IntentClassifier::compute_prototype(const std::vector<std::string>& examples) {
    auto embeddings = provider_->embed_batch(examples);
    if (embeddings.empty()) return {};
    std::vector<float> prototype(embeddings[0].size(), 0.0f);
    for (const auto& emb : embeddings) for (size_t i=0;i<emb.size();++i) prototype[i]+=emb[i];
    for (float& v : prototype) v /= static_cast<float>(embeddings.size());
    float norm=0; for(float v:prototype) norm+=v*v; norm=std::sqrt(norm); if(norm>0) for(float&v:prototype) v/=norm;
    return prototype;
}

float IntentClassifier::cosine_similarity(const std::vector<float>& a, const std::vector<float>& b) const {
    if (a.size()!=b.size() || a.empty()) return 0.0f;
    float dot=0,na=0,nb=0;
    for(size_t i=0;i<a.size();++i){dot+=a[i]*b[i];na+=a[i]*a[i];nb+=b[i]*b[i];}
    na=std::sqrt(na); nb=std::sqrt(nb);
    if(na==0||nb==0) return 0.0f;
    return dot/(na*nb);
}

} // namespace llamaseed
