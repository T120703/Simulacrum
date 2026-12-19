#include "consilium/intentio/recognizer/match_scoring.hpp"
#include "consilium/runtime/memoria_intent_retriever.hpp"
#include <cctype>
#include "memoria/engine/memoria_store.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace simulacrum::consilium::runtime {
namespace {
using memoria::FieldType;
using memoria::MemoriaStore;
using memoria::MemoryRecord;
using memoria::Json;
using intentio::IntentRecord;

std::runtime_error failure(const std::string& operation, memoria::MemoriaStatus status,
                           const std::string& message) {
    return std::runtime_error(operation + ": " + memoria::memoria_status_name(status) + ": " + message);
}
void require_field(const std::map<std::string, memoria::FieldSpec>& fields,
                   const char* name, FieldType type) {
    auto field = fields.find(name);
    if (field == fields.end() || field->second.type != type)
        throw std::invalid_argument(std::string("intent template requires field ") + name);
}
std::string content(const IntentRecord& record) {
    std::string result;
    for (const auto& s : record.patterns) if (!s.empty()) { if (!result.empty()) result += '\n'; result += s; }
    for (const auto& s : record.examples) if (!s.empty()) { if (!result.empty()) result += '\n'; result += s; }
    return result;
}
std::vector<MemoryRecord> owned_records(MemoriaStore& store, const std::string& sector,
                                        const std::string& template_id, const std::string& pack_id) {
    auto listed = store.list_sector(sector);
    if (!listed) throw failure("list_sector", listed.status, listed.error_message);
    std::vector<MemoryRecord> records;
    for (const auto& record : listed.value) {
        if (record.system.template_id != template_id || !record.metadata.is_object() ||
            record.metadata.value("intent_pack", std::string{}) != pack_id)
            throw std::runtime_error("sector contains a record not owned by this intent pack: " + sector);
        records.push_back(record);
    }
    return records;
}
} // namespace

MemoriaIntentRetriever::MemoriaIntentRetriever(MemoriaStore& store,
    std::map<std::string, std::string> templates)
    : store_(store), pack_templates_(std::move(templates)) {
    if (!store_.is_open()) throw std::invalid_argument("MemoriaStore must be open");
    std::set<std::string> sectors;
    const auto& schema = store_.schema();
    for (const auto& [pack_id, template_id] : pack_templates_) {
        if (pack_id.empty()) throw std::invalid_argument("empty intent pack id");
        const auto* t = schema.find_template(template_id);
        if (!t || t->is_abstract || !t->policy.searchable)
            throw std::invalid_argument("missing or non-searchable intent template: " + template_id);
        const auto* sector = schema.find_sector(t->policy.sector_id);
        if (!sector || !sector->searchable || !sectors.insert(t->policy.sector_id).second)
            throw std::invalid_argument("intent packs require distinct searchable sectors");
        for (const auto& other_id : schema.template_ids()) {
            const auto* other = schema.find_template(other_id);
            if (other && !other->is_abstract && other->template_id != template_id &&
                other->policy.sector_id == t->policy.sector_id)
                throw std::invalid_argument("intent sector must be exclusive to its template");
        }
        require_field(t->metadata_fields, "intent_key", FieldType::String);
        require_field(t->metadata_fields, "intent_pack", FieldType::String);
        require_field(t->metadata_fields, "intent_threshold", FieldType::Float);
        require_field(t->metadata_fields, "intent_metadata", FieldType::String);
        require_field(t->llm_content_fields, "text", FieldType::String);
        if (std::find(t->policy.embed_fields.begin(), t->policy.embed_fields.end(),
                      "llm_content.text") == t->policy.embed_fields.end())
            throw std::invalid_argument("intent template must embed llm_content.text");
        if (sector->residency == memoria::ResidencyTier::EphemeralRam)
            throw std::invalid_argument("ephemeral intent sector cannot persist groups");
    }
}

void MemoriaIntentRetriever::check_budget(const std::string& pack,size_t bytes) const {
    const auto& id=pack_templates_.at(pack);
    const auto& sector=store_.schema().find_template(id)->policy.sector_id;
    if(bytes&&store_.sector_search_budget(sector)>bytes)
        throw std::length_error("configure MemoriaConfig.search_sector_limits for sector "+sector);
}
void MemoriaIntentRetriever::upsert_group(const intentio::IntentPackConfig& config,
                                          const std::vector<IntentRecord>& records) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto binding = pack_templates_.find(config.pack_id);
    if (binding == pack_templates_.end()) throw std::invalid_argument("unbound intent pack: " + config.pack_id);
    if (config.read_only || protected_.count(config.pack_id) || !store_.is_open() || store_.is_read_only()) throw std::runtime_error("MemoriaStore is not writable");
    const auto& sector = store_.schema().find_template(binding->second)->policy.sector_id;
    check_budget(config.pack_id,config.ram_budget_bytes);
    std::vector<Json> payloads;
    std::set<std::string> keys;
    for (const auto& record : records) {
        if (record.pack_id != config.pack_id || record.key.empty() || !keys.insert(record.key).second ||
            (record.threshold && (!std::isfinite(*record.threshold) || *record.threshold < 0 || *record.threshold > 1)))
            throw std::invalid_argument("invalid intent record identity or threshold");

        const auto text = content(record);
        if (text.empty()) throw std::invalid_argument("intent record needs patterns or examples");
        Json payload = {{"metadata", {{"intent_key", record.key}, {"intent_pack", record.pack_id},
                          {"intent_threshold", record.threshold.value_or(0.f)},
                          {"intent_metadata", intentio::serialize_pack_records({record},config.pack_id)}}},
                        {"llm_content", {{"text", text}}}};
        auto checked = store_.schema().materialize_and_validate(binding->second, payload);
        if (!checked) throw failure("validate intent payload", checked.status, checked.error_message);
        payloads.push_back(std::move(payload));
    }
    auto old = owned_records(store_, sector, binding->second, config.pack_id);
    // Memoria has no multi-record transaction: add replacements first and roll them
    // back if a later add fails; old records stay intact on add failure.
    std::vector<std::string> added;
    try {
        for (const auto& payload : payloads) {
            auto result = store_.add(binding->second, payload);
            if (!result) throw failure("add intent", result.status, result.error_message);
            added.push_back(result.value.system.memory_id);
        }
    } catch (...) {
        for (const auto& id : added) (void)store_.remove(id);
        throw;
    }
    for (const auto& record : old) {
        auto result = store_.remove(record.system.memory_id);
        if (!result) throw failure("remove replaced intent", result.status, result.error_message);
    }
    if (config.residency == intentio::Residency::PinnedRam) {
        auto result = store_.pin_sector(sector);
        if (!result) throw failure("pin intent sector", result.status, result.error_message);
    }
}

void MemoriaIntentRetriever::protect_group(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!pack_templates_.count(id))throw std::invalid_argument("unbound intent pack: "+id);
    protected_.insert(id);
}
void MemoriaIntentRetriever::remove_group(const std::string& pack_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(protected_.count(pack_id)||store_.is_read_only())throw std::logic_error("read-only pack");
    const auto binding = pack_templates_.find(pack_id);
    if (binding == pack_templates_.end()) throw std::invalid_argument("unbound intent pack: " + pack_id);
    const auto& sector = store_.schema().find_template(binding->second)->policy.sector_id;
    for (const auto& record : owned_records(store_, sector, binding->second, pack_id)) {
        auto result = store_.remove(record.system.memory_id);
        if (!result) throw failure("remove intent", result.status, result.error_message);
    }
    auto result = store_.unpin_sector(sector);
    if (!result) throw failure("unpin intent sector", result.status, result.error_message);
}
void MemoriaIntentRetriever::pin_group(const std::string& pack_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto binding = pack_templates_.find(pack_id);
    if (binding == pack_templates_.end()) throw std::invalid_argument("unbound intent pack: " + pack_id);
    auto result = store_.pin_sector(store_.schema().find_template(binding->second)->policy.sector_id);
    if (!result) throw failure("pin intent sector", result.status, result.error_message);
}
void MemoriaIntentRetriever::unpin_group(const std::string& pack_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto binding = pack_templates_.find(pack_id);
    if (binding == pack_templates_.end()) throw std::invalid_argument("unbound intent pack: " + pack_id);
    auto result = store_.unpin_sector(store_.schema().find_template(binding->second)->policy.sector_id);
    if (!result) throw failure("unpin intent sector", result.status, result.error_message);
}

std::vector<intentio::IntentMatch> MemoriaIntentRetriever::search(const intentio::SearchRequest& request) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto binding = pack_templates_.find(request.pack_id);
    if (binding == pack_templates_.end()) return {};
    if (request.mode == intentio::GateMode::TriggerOnly) return {};
    const auto sector=store_.schema().find_template(binding->second)->policy.sector_id;
    auto decode=[&](const MemoryRecord& row){
        const auto raw=row.metadata.at("intent_metadata").get<std::string>();
        if(!raw.empty() && raw.front()=='[')
            return intentio::parse_pack_records(raw,request.pack_id).at(0);
        IntentRecord legacy;
        legacy.key=row.metadata.at("intent_key").get<std::string>();
        legacy.pack_id=request.pack_id;
        legacy.threshold=row.metadata.at("intent_threshold").get<float>();
        legacy.metadata=Json::parse(raw).get<std::map<std::string,std::string>>();
        legacy.examples={row.llm_content.at("text").get<std::string>()};
        return legacy;
    };
    if(request.mode==intentio::GateMode::Deterministic){
        std::vector<IntentRecord> records;
        for(const auto& row:owned_records(store_,sector,binding->second,request.pack_id))
            records.push_back(decode(row));
        intentio::IntentPackConfig pack;
        pack.pack_id=request.pack_id;
        intentio::InMemoryIntentRetriever local;
        local.upsert_group(pack,records);
        return local.search(request);
    }
    memoria::SearchQuery query;
    query.task = memoria::EmbeddingTask::Classification;
    query.lexical_only=request.mode==intentio::GateMode::Lexical;
    query.merge_lexical=request.mode==intentio::GateMode::Hybrid;
    query.allow_lexical_fallback=query.merge_lexical||request.semantic_fallback.value_or(false);
    query.sectors = {store_.schema().find_template(binding->second)->policy.sector_id};
    query.template_ids = {binding->second};
    // Fetch all candidates before limiting rejected matches.
    query.top_k = std::max<size_t>(16, request.scoring.top_k);
    std::map<std::string,float> reranked;
    if(request.scoring.use_reranker && query.merge_lexical){
        memoria::RecallRequest recall;
        recall.profile=memoria::RecallProfile::Custom;
        recall.search_task=memoria::EmbeddingTask::Classification;
        recall.query_text=request.text;
        recall.sectors=query.sectors;
        recall.template_ids=query.template_ids;
        recall.include_triggers=false;
        recall.allow_graph_expansion=false;
        recall.allow_iterative_fallback=false;
        recall.max_hits=query.top_k;
        auto ranked=store_.recall(recall);
        if(!ranked)throw failure("rerank intents",ranked.status,ranked.error_message);
        for(const auto& hit:ranked.value.hits)
            if(hit.signals.has_rerank)reranked[hit.record.system.memory_id]=hit.score;
    }
    // Custom recall reranks ambiguous results. Do not rerank those a second time.
    query.use_reranker=request.scoring.use_reranker && reranked.empty();
    auto result = store_.search(request.text, query);
    // Memoria truncates before intent scoring. Grow only saturated result sets.
    while (result && result.value.hits.size() == query.top_k) {
        if (query.top_k > std::numeric_limits<size_t>::max() / 8)
            throw std::overflow_error("Memoria candidate window too large");
        query.top_k *= 2;
        result = store_.search(request.text, query);
    }
    if (!result) throw failure("search intents", result.status, result.error_message);
    std::vector<intentio::IntentMatch> matches;
    for (const auto& hit : result.value.hits) {
        if (hit.record.system.sector_id != query.sectors.front() ||
            hit.record.system.template_id != binding->second ||
            !hit.record.metadata.is_object() ||
            hit.record.metadata.value("intent_pack", std::string{}) != request.pack_id)
            continue;
        intentio::IntentMatch match;
        match.source = query.lexical_only || (result.value.lexical_only_mode && !query.merge_lexical)
            ? intentio::MatchSource::Lexical
            : query.merge_lexical ? intentio::MatchSource::Hybrid : intentio::MatchSource::Semantic;
        match.key = hit.record.metadata.at("intent_key").get<std::string>();
        match.pack_id = request.pack_id;
        match.score = hit.score;
        match.threshold = hit.record.metadata.at("intent_threshold").get<float>();
        auto record=decode(hit.record);
        match.metadata=record.metadata;
        auto score=reranked.find(hit.record.system.memory_id);
        if(score!=reranked.end())match.score=score->second;
        if(!record.negative_examples.empty()){
            const auto vectors=query.lexical_only?std::vector<std::vector<float>>{}:
                store_.classification_embeddings(request.text,record.negative_examples);
            for(size_t i=1;i<vectors.size();++i)
                match.score=std::max(0.f,match.score-intentio::detail::cosine(vectors.front(),vectors[i],{}));
            if(vectors.empty()&&(query.lexical_only||query.allow_lexical_fallback)){
                for(const auto& negative:record.negative_examples){
                    if(negative.empty())continue;
                    const auto match_at=std::search(request.text.begin(),request.text.end(),
                        negative.begin(),negative.end(),[](unsigned char a,unsigned char b){
                            return std::tolower(a)==std::tolower(b);
                        });
                    if(match_at!=request.text.end()){match.score=0;break;}
                }
            }
        }
        matches.push_back(std::move(match));
    }
    intentio::detail::finalize_matches(matches, request.scoring);
    return matches;
}
bool MemoriaIntentRetriever::ready() const { return store_.is_open(); }
// Search is uncached by the adapter; MemoriaStore::search does not cache query hits.
void MemoriaIntentRetriever::invalidate_cache() {}
} // namespace simulacrum::consilium::runtime
