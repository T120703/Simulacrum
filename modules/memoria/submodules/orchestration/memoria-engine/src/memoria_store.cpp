#include "memoria/engine/memoria_store.hpp"

#include "coordinator_db.hpp"
#include "search_index_coordinator.hpp"
#include "shard_manager.hpp"
#include "sector_layout.hpp"
#include "memoria/embedding/fingerprint_guard.hpp"
#include "memoria/hcsr_graph/hcsr_graph_index.hpp"
#include "memoria/lexical_index/lexical_index.hpp"
#include "memoria/recall/activation_scorer.hpp"
#include "memoria/recall/grounding_evaluator.hpp"
#include "memoria/recall/recall_compiler.hpp"
#include "memoria/recall/recall_frame_cache.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <unordered_set>
#include "memoria/common/math_utils.hpp"

namespace simulacrum::memoria {
namespace {
using Clock = std::chrono::steady_clock;
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
std::string default_sector(const SchemaRegistry& s, const std::string& id) {
    auto* t=s.find_template(id); return t ? t->policy.sector_id : std::string{};
}
Result<void> fail(MemoriaStatus s, const std::string& m) { return Result<void>::error(s,m); }
bool active_record(const MemoryRecord& r) { return r.system.lifecycle_status=="active"; }
std::string topic_of(const MemoryRecord& r) { return r.metadata.value("topic_id", std::string{}); }
}

class MemoriaStore::Impl {
public:
    mutable std::shared_mutex mutex;
    mutable std::mutex event_mutex;
    bool opened=false, read_only=false, lexical_only=false;
    MemoriaConfig cfg;
    SchemaRegistry schemas;
    EmbeddingAdapter::Ptr embedder;
    RerankerAdapter::Ptr reranker;
    CoordinatorDB db;
    mutable ShardManager shards;
    mutable SearchIndexCoordinator indexes;
    HcsrGraphIndex graph;
    PinnedSectorCache pinned;
    mutable RecallFrameCache frames;
    std::unordered_map<std::string,MemoryRecord> ephemeral;
    size_t ephemeral_bytes=0;
    uint64_t next_ephemeral_id=1;
    uint64_t next_subscription=1;
    std::unordered_map<uint64_t,EventCallback> callbacks;
    RecallConfig recall_cfg;

    Impl(): pinned(), frames(32) {}
    Result<void> ensure_open() const { return opened ? Result<void>::success() : fail(MemoriaStatus::ErrorNotOpen,"MemoriaStore is not open"); }
    std::filesystem::path vector_index_dir() const {
        auto dir = std::filesystem::path(cfg.storage_dir) / "search_index";
        if (cfg.index_namespace_by_fingerprint && embedder && embedder->ready()) {
            dir /= FingerprintGuard::short_space_hash(
                embedder->effective_identity(), cfg.vector_precision, cfg.distance_metric);
        }
        return dir;
    }
    Result<void> guard(const MemoryRecord& r, MutationOrigin o) const {
        auto* t=schemas.find_template(r.system.template_id); if(!t)return fail(MemoriaStatus::ErrorTemplateNotFound,"template missing");
        const auto* s=schemas.find_sector(t->policy.sector_id);
        if(cfg.enforce_write_guard && s && !can_mutate_with_guard(s->default_write_guard,o)) return fail(MemoriaStatus::ErrorWriteGuardViolation,"write guard rejected mutation");
        return Result<void>::success();
    }
    void emit(ChangeEvent e) {
        std::vector<EventCallback> copy;
        { std::lock_guard<std::mutex> l(event_mutex); for(auto& x:callbacks)copy.push_back(x.second); }
        for(auto& cb:copy) if(cb) { try { cb(e); } catch(...) {} }
    }
    void invalidate(const std::string& id="", const std::string& topic="") {
        if(!id.empty())frames.mark_memory_changed(id); else if(!topic.empty())frames.mark_topic_changed(topic); else frames.mark_all_stale();
    }
    std::vector<std::string> sectors(const std::vector<std::string>& requested) const {
        if(!requested.empty()) return requested;
        return schemas.searchable_sectors();
    }
    Result<MemoryRecord> load(const std::string& id) const {
        auto ephemeral_it=ephemeral.find(id);
        if(ephemeral_it!=ephemeral.end()) return Result<MemoryRecord>::success(ephemeral_it->second);
        auto loc=db.find_location(id); if(!loc)return Result<MemoryRecord>::error(loc.status,loc.error_message);
        if(loc.value.residency==ResidencyTier::EphemeralRam) return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotFound,"ephemeral record missing");
        if(loc.value.residency==ResidencyTier::PinnedRam){ auto c=pinned.get(id); if(c)return Result<MemoryRecord>::success(c->record); }
        return shards.get_record(loc.value.sector_id,id);
    }
    Result<std::vector<float>> document_embedding(const std::string& tid,const MemoryRecord& r) const {
        if(!embedder || !embedder->ready()) return Result<std::vector<float>>::error(MemoriaStatus::ErrorEmbeddingNotReady,"embedding adapter is not ready");
        auto v=embedder->embed_document(schemas.extract_embed_text(tid,r),schemas.extract_embed_title(tid,r));
        if(v.empty())return Result<std::vector<float>>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding failed");
        return Result<std::vector<float>>::success(std::move(v));
    }
    Result<void> index_record(const MemoryRecord& r,const std::vector<float>* vec) {
        auto* t=schemas.find_template(r.system.template_id); if(!t)return fail(MemoriaStatus::ErrorTemplateNotFound,"template missing");
        if(r.system.residency==ResidencyTier::EphemeralRam) return Result<void>::success();
        auto gov=schemas.project_governance(r.system.template_id,r);
        std::string text=schemas.extract_embed_text(r.system.template_id,r);
        if(vec && indexes.vectors_ready()) {
            IndexRetryEntry queued;queued.memory_id=r.system.memory_id;queued.sector_id=r.system.sector_id;
            queued.record_version=r.system.record_version;queued.embedding=*vec;
            auto saved=db.enqueue_index_retry(queued);if(!saved)return saved;
        }
        auto x=indexes.upsert_active(r.system.sector_id,false,r.system.residency==ResidencyTier::PinnedRam,r.system.memory_id,vec,text,gov.entities,schemas.extract_search_metadata(r.system.template_id,r));
        if(x && vec && indexes.vectors_ready()) return db.remove_index_retry(r.system.memory_id);
        if(!x && x.status!=MemoriaStatus::ErrorDatabaseFull) (void)db.remove_index_retry(r.system.memory_id);
        return x;
    }
    Result<void> retry_index_queue(const std::string& sector) {
        auto queued=db.list_index_retries(sector);if(!queued)return fail(queued.status,queued.error_message);
        for(auto& item:queued.value) {
            auto location=db.find_location(item.memory_id);
            if(!location) { if(location.status==MemoriaStatus::ErrorNotFound){(void)db.remove_index_retry(item.memory_id);continue;} return fail(location.status,location.error_message); }
            if(location.value.lifecycle_status!="active") { (void)db.remove_index_retry(item.memory_id);continue; }
            auto record=shards.get_record(location.value.sector_id,item.memory_id);
            if(!record) { if(record.status==MemoriaStatus::ErrorNotFound){(void)db.remove_index_retry(item.memory_id);continue;} return fail(record.status,record.error_message); }
            if(record.value.system.record_version!=item.record_version && embedder && embedder->ready()) {
                auto fresh=document_embedding(record.value.system.template_id,record.value);
                if(!fresh)return fail(fresh.status,fresh.error_message);
                item.embedding=std::move(fresh.value);item.record_version=record.value.system.record_version;
                item.sector_id=record.value.system.sector_id;
                auto saved=db.enqueue_index_retry(item);if(!saved)return saved;
            }
            auto indexed=index_record(record.value,&item.embedding);
            if(!indexed && indexed.status==MemoriaStatus::ErrorDatabaseFull) break;
            if(!indexed)return indexed;
        }
        return Result<void>::success();
    }
    Result<MemoryRecord> add_impl(const std::string& tid,const Json& input,const std::vector<float>* supplied,MutationOrigin origin,std::unique_lock<std::shared_mutex>& lock) {
        auto m=schemas.materialize_and_validate(tid,input); if(!m)return Result<MemoryRecord>::error(m.status,m.error_message);
        MemoryRecord r; r.metadata=m.value.metadata; r.llm_content=m.value.llm_content; r.system.template_id=tid;
        r.system.sector_id=default_sector(schemas,tid); r.system.epistemic=m.value.resolved_epistemic;
        auto* t=schemas.find_template(tid); if(!t)return Result<MemoryRecord>::error(MemoriaStatus::ErrorTemplateNotFound,"template missing");
        r.system.layer=t->policy.layer; auto gov=schemas.project_governance(tid,r); r.system.residency=gov.residency;
        auto g=guard(r,origin); if(!g)return Result<MemoryRecord>::error(g.status,g.error_message);
        std::vector<float> emb; const std::vector<float>* ep=supplied;
        if(!ep && r.system.residency!=ResidencyTier::EphemeralRam && embedder && embedder->ready()) { auto e=document_embedding(tid,r); if(e){emb=std::move(e.value);ep=&emb;} }
        if(!ep && r.system.residency!=ResidencyTier::EphemeralRam && indexes.vectors_ready()) return Result<MemoryRecord>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding unavailable");
        if(ep && embedder && embedder->effective_dimension()>0 && static_cast<int32_t>(ep->size())!=embedder->effective_dimension()) return Result<MemoryRecord>::error(MemoriaStatus::ErrorDimensionMismatch,"embedding dimension mismatch");
        std::string id; uint32_t node=0;
        if(r.system.residency==ResidencyTier::EphemeralRam){
            id="ephemeral_ram:"+std::to_string(next_ephemeral_id++);
            node=static_cast<uint32_t>(next_ephemeral_id);
        } else { auto al=db.allocate_ids(t->policy.id_prefix,id,node); if(!al)return Result<MemoryRecord>::error(al.status,al.error_message); }
        auto tm=now_ms(); r.system.memory_id=id;r.system.node_id=node;r.system.created_at=tm;r.system.updated_at=tm;r.system.last_reinforced_at=tm;
        r.system.record_version=1; r.system.lifecycle_status=t->policy.default_status; r.system.is_resident_ram=r.system.residency==ResidencyTier::EphemeralRam||r.system.residency==ResidencyTier::PinnedRam;
        auto loc=schemas.project_governance(tid,r);
        if(r.system.residency==ResidencyTier::EphemeralRam){
            ephemeral[id]=r;
            ephemeral_bytes+=r.metadata.dump().size()+r.llm_content.dump().size();
        } else {
            auto tx=db.begin_transaction();if(!tx)return Result<MemoryRecord>::error(tx.status,tx.error_message);
            auto put=shards.put_record(r.system.sector_id,r);
            if(!put){db.rollback_transaction();return Result<MemoryRecord>::error(put.status,put.error_message);}
            MemoryLocation ml;ml.memory_id=id;ml.node_id=node;ml.template_id=tid;ml.sector_id=r.system.sector_id;ml.topic_id=topic_of(r);ml.layer=r.system.layer;ml.residency=r.system.residency;ml.searchable=t->policy.searchable;ml.is_pinned=loc.pinned;ml.lifecycle_status=r.system.lifecycle_status;ml.epistemic=r.system.epistemic;ml.updated_at=tm;
            auto up=db.upsert_location(ml); if(!up){db.rollback_transaction();shards.remove_record(r.system.sector_id,id);return Result<MemoryRecord>::error(up.status,up.error_message);}
            if(ep && indexes.vectors_ready() && r.system.lifecycle_status=="active") {
                IndexRetryEntry retry;retry.memory_id=id;retry.sector_id=r.system.sector_id;
                retry.record_version=r.system.record_version;retry.embedding=*ep;
                auto queued=db.enqueue_index_retry(retry);
                if(!queued){db.rollback_transaction();shards.remove_record(r.system.sector_id,id);return Result<MemoryRecord>::error(queued.status,queued.error_message);}
            }
            auto rev=db.bump_store_revision(); if(!rev){db.rollback_transaction();return Result<MemoryRecord>::error(rev.status,rev.error_message);}
            auto co=db.commit_transaction();if(!co)return Result<MemoryRecord>::error(co.status,co.error_message);
            auto ix=index_record(r,ep); if(!ix) { /* durable record remains recoverable; caller sees index-independent write-through success */ }
        }
        if(loc.pinned){auto p=pinned.upsert(r,schemas);(void)p;}
        invalidate(id,topic_of(r)); ChangeEvent ev;ev.kind=EventKind::Added;ev.memory_id=id;ev.sector_id=r.system.sector_id;ev.template_id=tid;ev.topic_id=topic_of(r);ev.lifecycle_status=r.system.lifecycle_status;ev.store_revision=db.store_revision();ev.timestamp_ms=tm;lock.unlock();emit(ev);
        return Result<MemoryRecord>::success(std::move(r));
    }
    Result<SearchResult> search_vec(const std::vector<float>& qv, const SearchQuery& q, const std::string& query_text = {}) const {
        SearchResult out; out.lexical_only_mode = lexical_only;
        auto secs = sectors(q.sectors); out.searched_sectors = secs;
        if (q.top_k == 0) return Result<SearchResult>::success(std::move(out));
        std::unordered_map<std::string, bool> ep; for (const auto& s : secs) ep[s] = false;
        std::unordered_map<std::string, float> scores;
        std::vector<ScopedCandidateRef> scoped_candidates;
        std::vector<std::string> scoped_ids;
        std::unordered_map<std::string, AnchorTrace> anchor_traces;
        if (q.anchor_scope.active()) {
            out.anchor_scope_applied = true;
            out.anchor_ids = q.anchor_scope.anchor_ids;
            GraphQuery graph_query;
            graph_query.relations = q.anchor_scope.relations;
            graph_query.direction = q.anchor_scope.direction;
            graph_query.max_depth = q.anchor_scope.max_hops;
            graph_query.max_nodes = q.anchor_scope.max_candidates;
            graph_query.include_start = q.anchor_scope.include_anchors;
            graph_query.include_archived = q.anchor_scope.allow_non_active;
            auto associated = traverse(q.anchor_scope.anchor_ids, graph_query);
            if (!associated) return Result<SearchResult>::error(associated.status, associated.error_message);
            for (const auto& hit : associated.value.nodes) {
                const auto& record = hit.record;
                if (!q.sectors.empty() && std::find(q.sectors.begin(), q.sectors.end(), record.system.sector_id) == q.sectors.end()) continue;
                if (!q.template_ids.empty() && std::find(q.template_ids.begin(), q.template_ids.end(), record.system.template_id) == q.template_ids.end()) continue;
                scoped_ids.push_back(record.system.memory_id);
                scoped_candidates.push_back({record.system.memory_id, record.system.sector_id,
                    record.system.residency == ResidencyTier::EphemeralRam});
                anchor_traces[record.system.memory_id] = AnchorTrace{
                    q.anchor_scope.anchor_ids.front(), static_cast<uint32_t>(hit.depth),
                    hit.via_relation, hit.from_memory_id};
            }
        }
        if (!q.lexical_only && !qv.empty() && indexes.vectors_ready()) {
            auto top_k = std::max<size_t>(q.top_k * 4, q.top_k);
            auto sr = q.anchor_scope.active()
                ? indexes.score_scoped_candidates(qv, scoped_candidates, top_k, q.min_score, q.template_ids, q.filters)
                : indexes.search_vectors(qv, secs, ep, top_k, q.min_score, q.template_ids, q.filters);
            if (sr) {
                out.total_scanned = sr.value.total_scanned;
                out.searched_sectors = sr.value.searched_sectors;
                for (const auto& h : sr.value.candidates) scores[h.memory_id] = h.score;
            }
        }
        if (q.lexical_only || q.merge_lexical || (q.allow_lexical_fallback && (lexical_only || scores.empty()))) {
            if (q.lexical_only || (q.allow_lexical_fallback && scores.empty())) out.lexical_only_mode=true;
            if (!query_text.empty()) {
                if (q.anchor_scope.active()) {
                    auto lex = indexes.score_lexical_candidates(query_text, scoped_ids);
                    if (!lex && q.lexical_only) return Result<SearchResult>::error(lex.status,lex.error_message);
                    if (lex) for (const auto& h : lex.value) scores[h.first] = std::max(scores[h.first], h.second.bm25_normalized);
                } else {
                    auto lex = indexes.search_lexical(query_text, secs, std::max<size_t>(q.top_k * 4, q.top_k));
                    if (!lex && q.lexical_only) return Result<SearchResult>::error(lex.status,lex.error_message);
                    if (lex) for (const auto& h : lex.value.hits) scores[h.memory_id] = std::max(scores[h.memory_id], h.bm25_normalized);
                }
            }
        }
        std::vector<SearchHit> hits;
        for (const auto& item : scores) { auto rr = load(item.first); if (!rr || (!q.anchor_scope.allow_non_active && !active_record(rr.value))) continue; const auto& r = rr.value;
            if (!q.template_ids.empty() && std::find(q.template_ids.begin(), q.template_ids.end(), r.system.template_id) == q.template_ids.end()) continue;
            std::optional<AnchorTrace> trace;
            auto trace_it = anchor_traces.find(item.first);
            if (trace_it != anchor_traces.end()) trace = trace_it->second;
            hits.push_back(SearchHit{item.second, r.system.sector_id, std::move(trace), r}); }
        std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.score > b.score; });
        if (hits.size() > q.top_k) hits.resize(q.top_k);
        out.hits = std::move(hits); return Result<SearchResult>::success(std::move(out));
    }
    Result<RecallResult> recall_impl(const RecallRequest& req, std::vector<float> reusable={}) const {
        std::shared_lock<std::shared_mutex> store_lock(mutex);
        const auto start = Clock::now();
        RecallResult result;
        auto plan = RecallCompiler::compile(req, recall_cfg);
        std::vector<float> qv=req.query_vector.empty()?std::move(reusable):req.query_vector;
        std::vector<RecallCandidateInput> candidates;
        auto add_candidate=[&](MemoryRecord r,RecallChannel c,float sem=0,float lex=0){RecallCandidateInput x;x.record=std::move(r);x.channel=c;x.topic_id=topic_of(x.record);x.semantic_raw=sem;x.lexical_norm=lex;x.effect=schemas.project_governance(x.record.system.template_id,x.record).effect;x.priority=schemas.project_governance(x.record.system.template_id,x.record).priority;x.rendered_line=schemas.render_record(x.record,req.render_mode);x.estimated_tokens=PinnedSectorCache::estimate_tokens(x.rendered_line);candidates.push_back(std::move(x));};
        if(plan.run_pinned_always||req.include_pinned_always){auto p=pinned.assemble_pinned_context(PinnedContextRequest{req.topic_id,req.context_tags,req.trigger_keys,{},req.render_mode,req.token_budget?req.token_budget:recall_cfg.default_token_budget});(void)p;
          auto pe=pinned.stats();for(auto& sec:pe.active_sectors)for(auto& en:pinned.list_sector(sec))if(en.gov.activation==ActivationMode::Always)add_candidate(en.record,RecallChannel::PinnedAlways);}
        if((plan.run_triggers||req.include_triggers)&&!req.trigger_keys.empty()){auto t=pinned.match_triggers(req.trigger_keys,TriggerFilter{req.topic_id,req.sectors,req.context_tags});for(auto& e:t.all_matches)add_candidate(e.record,RecallChannel::TriggerMatch);}
        if(plan.run_by_id){for(auto& id:req.pin_ids){auto r=load(id);if(r)add_candidate(r.value,RecallChannel::ById);}for(auto& id:req.anchor_ids){auto r=load(id);if(r)add_candidate(r.value,RecallChannel::ById);}}
        std::unordered_map<std::string,float> semantic;
        if(plan.run_hybrid_search&&(!qv.empty()||lexical_only)){SearchQuery sq;sq.top_k=std::max<size_t>(plan.max_hits*4,plan.max_hits);sq.sectors=req.sectors;sq.template_ids=req.template_ids;auto sr=search_vec(qv,sq,plan.normalized_query);if(sr){for(auto& h:sr.value.hits)semantic[h.record.system.memory_id]=h.score;for(auto& h:sr.value.hits)add_candidate(h.record,RecallChannel::HybridSearch,h.score);}}
        if(plan.run_graph_expand&&!req.anchor_ids.empty()){GraphQuery g;g.max_depth=static_cast<int>(plan.max_graph_hops);g.max_nodes=plan.max_hits*4;g.include_start=false;auto tr=traverse(req.anchor_ids,g);if(tr)for(auto& h:tr.value.nodes){AnchorTrace at;at.anchor_id=req.anchor_ids.front();at.hop_depth=h.depth;at.via_relation=h.via_relation;at.from_memory_id=h.from_memory_id;auto n=candidates.size();add_candidate(h.record,RecallChannel::GraphAssociation);candidates[n].anchor_trace=at;candidates[n].graph=std::pow(recall_cfg.graph_hop_decay,static_cast<float>(h.depth));}}
        auto lex=indexes.score_lexical_candidates(plan.normalized_query,[&](){std::vector<std::string> ids;for(auto& c:candidates)ids.push_back(c.record.system.memory_id);return ids;}());
        if(lex)for(auto& c:candidates){auto i=lex.value.find(c.record.system.memory_id);if(i!=lex.value.end())c.lexical_norm=i->second.bm25_normalized;}
        auto rank = reranker;
        const auto recall_config = recall_cfg;
        const bool recall_lexical_only = lexical_only;
        ScoringContext ctx;
        ctx.target_topic_id = req.topic_id;
        ctx.lexical_only_mode = recall_lexical_only;
        ctx.task_difficulty = req.task_difficulty;
        ctx.now_ms = now_ms();
        ctx.max_hits = plan.max_hits;
        ctx.token_budget = plan.token_budget;

        ActivationScorer scorer;
        const auto preliminary = scorer.score_and_select(candidates, recall_config, ctx);
        GroundingInput preliminary_input;
        preliminary_input.hits = &preliminary.selected_hits;
        preliminary_input.background_count = result.telemetry.background_count;
        preliminary_input.top_semantic_raw = preliminary.top_semantic_raw;
        preliminary_input.top_semantic_cal = preliminary.top_semantic_cal;
        preliminary_input.lexical_only_mode = recall_lexical_only;
        preliminary_input.mandatory_only_query = plan.mandatory_only;
        const auto preliminary_grounding = GroundingEvaluator::evaluate(preliminary_input, recall_config);
        const bool ambiguous_zone = GroundingEvaluator::is_ambiguous_zone(
            preliminary.selected_hits, preliminary_grounding, recall_config);

        std::vector<std::string> rerank_docs;
        const size_t rerank_count = std::min(candidates.size(), recall_config.max_rerank_candidates);
        if (ambiguous_zone && rank && rank->ready())
            for (size_t i = 0; i < rerank_count; ++i) rerank_docs.push_back(candidates[i].rendered_line);
        store_lock.unlock();
        if (ambiguous_zone && rank && rank->ready() && !rerank_docs.empty()) {
            auto rr = rank->score_pairs(plan.normalized_query, rerank_docs);
            if (rr.size() == rerank_count) {
                for (size_t i = 0; i < rerank_count; ++i) {
                    candidates[i].has_rerank = true;
                    candidates[i].rerank_score = rr[i];
                }
                result.telemetry.reranker_invoked = true;
            }
        }
        auto selected = scorer.score_and_select(std::move(candidates), recall_config, ctx);
        result.hits = std::move(selected.selected_hits);
        result.telemetry.pruned_candidates = std::move(selected.pruned_candidates);
        result.telemetry.total_tokens_used = selected.total_tokens_used;
        result.telemetry.top_semantic_raw = selected.top_semantic_raw;
        result.telemetry.top_semantic_cal = selected.top_semantic_cal;
        GroundingInput gi;gi.hits=&result.hits;gi.background_count=result.hits.size();gi.top_semantic_raw=selected.top_semantic_raw;gi.top_semantic_cal=selected.top_semantic_cal;gi.lexical_only_mode=recall_lexical_only;gi.mandatory_only_query=plan.mandatory_only;result.grounding=GroundingEvaluator::evaluate(gi,recall_config);result.telemetry.elapsed_ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();return Result<RecallResult>::success(std::move(result));
    }
    Result<GraphTraverseResult> traverse(const std::vector<std::string>& starts,const GraphQuery& q) const {
        GraphTraverseResult out;out.start_ids=starts;std::vector<uint32_t> nodes;std::unordered_map<uint32_t,std::string> ids;
        for(auto& id:starts){auto l=db.find_location(id);if(l){nodes.push_back(l.value.node_id);ids[l.value.node_id]=id;}}
        uint16_t mask=0xFFFFu;if(!q.relations.empty()){mask=0;for(auto x:q.relations)mask|=relation_bit(x);}auto t=graph.traverse_nodes(nodes,q.direction,mask,q.max_depth,q.max_nodes,q.include_start);if(!t)return Result<GraphTraverseResult>::error(t.status,t.error_message);
        for(auto& v:t.value.nodes){auto l=db.find_location_by_node_id(v.node_id);if(!l)continue;ids[v.node_id]=l.value.memory_id;if(!q.include_archived&&l.value.lifecycle_status!="active")continue;auto r=load(l.value.memory_id);if(!r)continue;GraphNodeHit h;h.depth=v.depth;h.via_relation=v.via_relation;h.from_memory_id=ids[v.from_node_id];h.record=std::move(r.value);out.nodes.push_back(std::move(h));}
        for(auto& e:t.value.edges){auto a=db.find_location_by_node_id(e.src_node_id),b=db.find_location_by_node_id(e.dst_node_id);if(a&&b)out.edges.push_back({a.value.memory_id,b.value.memory_id,e.relation,"",e.created_at});}return Result<GraphTraverseResult>::success(std::move(out));
    }
};

MemoriaStore::MemoriaStore():impl_(std::make_unique<Impl>()){}
MemoriaStore::~MemoriaStore(){close();}
Result<void> MemoriaStore::open(const std::string& p,EmbeddingAdapter::Ptr e){try{return open(load_memoria_config(p),std::move(e));}catch(const std::exception&x){return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,x.what());}}
Result<void> MemoriaStore::open(const MemoriaConfig& input,EmbeddingAdapter::Ptr e){
 MemoriaConfig c=input;
 if(!c.storage_dir.empty()){
    std::error_code error;
    auto root=std::filesystem::absolute(c.storage_dir,error);
    if(error)return fail(MemoriaStatus::ErrorStorageIo,error.message());
    c.storage_dir=root.lexically_normal().string();
 }
 auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(x.opened)return fail(MemoriaStatus::ErrorBusy,"already open");if(!layout::valid(c))return fail(MemoriaStatus::ErrorInvalidConfig,"invalid sector namespace");if(c.storage_dir.empty())return fail(MemoriaStatus::ErrorInvalidConfig,"storage_dir required");x.cfg=c;x.recall_cfg=c.recall;x.frames.set_capacity(c.recall.max_cached_frames);x.embedder=std::move(e);x.schemas.clear();if(c.schema_paths.empty()){auto base=x.schemas.load_builtin_defaults();if(!base)return base;}else{for(auto&p:c.schema_paths){auto a=std::filesystem::is_directory(p)?x.schemas.add_definitions_from_directory(p):x.schemas.add_definitions_from_file(p);if(!a)return a;}}for(auto&s:c.sector_overrides)x.schemas.register_sector_override(s);auto sr=x.schemas.compile();if(!sr)return sr;
 auto dir=std::filesystem::path(c.storage_dir);std::error_code ec;std::filesystem::create_directories(dir,ec);if(ec)return fail(MemoriaStatus::ErrorStorageIo,ec.message());auto a=x.db.open((dir/"memory_main.sqlite").string(),c);if(!a)return a;auto b=x.shards.open((dir/"shards").string(),c);if(!b){x.db.close();return b;}auto g=x.graph.attach(x.db.handle_view(),c.hcsr);if(!g){x.shards.close();x.db.close();return g;}if(x.embedder){x.embedder->set_prompt_profile(c.embedding_prompt);}if(x.embedder&&x.embedder->ready()&&x.embedder->effective_dimension()>0){auto vector_dir=x.vector_index_dir();auto i=x.indexes.open((dir/"lexical").string(),vector_dir.string(),c,x.embedder->effective_dimension());if(!i){x.lexical_only=true;auto z=x.indexes.open_lexical_only((dir/"lexical").string(),c);if(!z)return z;}}else{auto z=x.indexes.open_lexical_only((dir/"lexical").string(),c);if(!z)return z;x.lexical_only=true;}
 x.pinned.configure(c.pinned_cache);x.ephemeral.clear();x.ephemeral_bytes=0;auto locs=x.db.list_locations();if(!locs)return Result<void>::error(locs.status,locs.error_message);for(auto& loc:locs.value){if(loc.residency==ResidencyTier::EphemeralRam)continue;auto r=x.shards.get_record(loc.sector_id,loc.memory_id);if(!r)continue;if(r.value.system.residency==ResidencyTier::PinnedRam){auto q=x.pinned.upsert(r.value,x.schemas);(void)q;}if(r.value.system.lifecycle_status=="active"){auto ix=x.indexes.upsert_active(loc.sector_id,false,loc.residency==ResidencyTier::PinnedRam,loc.memory_id,nullptr,x.schemas.extract_embed_text(loc.template_id,r.value),x.schemas.project_governance(loc.template_id,r.value).entities,x.schemas.extract_search_metadata(loc.template_id,r.value));(void)ix;}}
 x.read_only=false;x.opened=true;auto retries=x.db.list_index_retries();if(retries){std::unordered_set<std::string> sectors;for(const auto& item:retries.value)sectors.insert(item.sector_id);for(const auto& sector:sectors)(void)x.retry_index_queue(sector);}return Result<void>::success();}
Result<void> MemoriaStore::flush(){auto&x=*impl_;std::shared_lock<std::shared_mutex>l(x.mutex);auto o=x.ensure_open();if(!o)return o;return x.indexes.flush_all();}
void MemoriaStore::close(){if(!impl_)return;auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return;if(x.cfg.auto_flush_on_close)x.indexes.flush_all();x.frames.clear();x.pinned.clear();x.indexes.close();x.graph.close();x.shards.close();x.db.close();x.ephemeral.clear();x.ephemeral_bytes=0;x.opened=false;}
bool MemoriaStore::is_open()const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return impl_->opened;}bool MemoriaStore::is_read_only()const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return impl_->read_only;}bool MemoriaStore::is_lexical_only()const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return impl_->lexical_only;}
Result<MemoryRecord> MemoriaStore::add(const std::string&t,const Json&p,MutationOrigin o){auto&x=*impl_; EmbeddingAdapter::Ptr adapter; std::vector<float> embedding; bool embedding_failed=false; { std::shared_lock<std::shared_mutex> l(x.mutex); if(!x.opened)return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotOpen,"closed"); auto materialized=x.schemas.materialize_and_validate(t,p); if(!materialized)return Result<MemoryRecord>::error(materialized.status,materialized.error_message); MemoryRecord record; record.metadata=materialized.value.metadata; record.llm_content=materialized.value.llm_content; record.system.template_id=t; record.system.sector_id=default_sector(x.schemas,t); record.system.epistemic=materialized.value.resolved_epistemic; auto* schema=x.schemas.find_template(t); if(!schema)return Result<MemoryRecord>::error(MemoriaStatus::ErrorTemplateNotFound,"template missing"); record.system.layer=schema->policy.layer; auto gov=x.schemas.project_governance(t,record); if(gov.residency!=ResidencyTier::EphemeralRam){adapter=x.embedder; if(adapter&&adapter->ready()){auto e=x.document_embedding(t,record); if(e)embedding=std::move(e.value); else embedding_failed=true;}} } if(adapter&&adapter->ready()&&embedding.empty())embedding_failed=true; std::unique_lock<std::shared_mutex> l(x.mutex); if(!x.opened)return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotOpen,"closed"); if(embedding_failed&&x.indexes.vectors_ready())return Result<MemoryRecord>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding unavailable"); return x.add_impl(t,p,embedding.empty()?nullptr:&embedding,o,l);}Result<MemoryRecord> MemoriaStore::add(const std::string&t,const Json&p,const std::vector<float>&v,MutationOrigin o){auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotOpen,"closed");return x.add_impl(t,p,&v,o,l);}
Result<MemoryRecord> MemoriaStore::get(const std::string&id)const{auto&x=*impl_;std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotOpen,"closed");auto record=x.load(id);if(!record)return record;auto pinned=x.pinned.get(id);return pinned?Result<MemoryRecord>::success(pinned->record):record;}Result<MemoryLocation> MemoriaStore::locate(const std::string&id)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);if(!impl_->opened)return Result<MemoryLocation>::error(MemoriaStatus::ErrorNotOpen,"closed");auto it=impl_->ephemeral.find(id);if(it!=impl_->ephemeral.end()){const auto&r=it->second;MemoryLocation m;m.memory_id=id;m.node_id=r.system.node_id;m.template_id=r.system.template_id;m.sector_id=r.system.sector_id;m.topic_id=topic_of(r);m.layer=r.system.layer;m.residency=ResidencyTier::EphemeralRam;m.lifecycle_status=r.system.lifecycle_status;m.epistemic=r.system.epistemic;auto*t=impl_->schemas.find_template(r.system.template_id);if(t)m.searchable=t->policy.searchable;return Result<MemoryLocation>::success(std::move(m));}return impl_->db.find_location(id);}
Result<void> MemoriaStore::pin_sector(const std::string&s){std::unique_lock<std::shared_mutex>l(impl_->mutex);auto&x=*impl_;if(!x.opened)return fail(MemoriaStatus::ErrorNotOpen,"closed");auto r=x.db.list_locations(s,"active");if(!r)return fail(r.status,r.error_message);for(auto&a:r.value){auto m=x.load(a.memory_id);if(!m)continue;auto resident=m.value;resident.system.is_resident_ram=true;auto p=x.pinned.upsert(resident,x.schemas);if(!p)return fail(p.status,p.error_message);auto z=x.indexes.pin_vector_sector(s);(void)z;}ChangeEvent ev;ev.kind=EventKind::SectorPinChanged;ev.sector_id=s;ev.lifecycle_status="pinned";ev.store_revision=x.db.store_revision();ev.timestamp_ms=now_ms();l.unlock();x.emit(ev);return Result<void>::success();}
Result<void> MemoriaStore::unpin_sector(const std::string&s){std::unique_lock<std::shared_mutex>l(impl_->mutex);auto&x=*impl_;if(!x.opened)return fail(MemoriaStatus::ErrorNotOpen,"closed");x.pinned.remove_sector(s);auto result=x.indexes.unpin_vector_sector(s);if(!result)return result;ChangeEvent ev;ev.kind=EventKind::SectorPinChanged;ev.sector_id=s;ev.lifecycle_status="unpinned";ev.store_revision=x.db.store_revision();ev.timestamp_ms=now_ms();l.unlock();x.emit(ev);return Result<void>::success();}
Result<std::vector<MemoryRecord>> MemoriaStore::list_sector(const std::string&s,const SectorFilter&f)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);std::vector<MemoryRecord> out;if(!impl_->opened)return Result<std::vector<MemoryRecord>>::error(MemoriaStatus::ErrorNotOpen,"closed");auto p=impl_->pinned.list_sector(s,f);for(auto&e:p)out.push_back(e.record);if(p.empty()){auto loc=impl_->db.list_locations(s,"active");if(!loc)return Result<std::vector<MemoryRecord>>::error(loc.status,loc.error_message);for(auto&a:loc.value){auto r=impl_->load(a.memory_id);if(r)out.push_back(r.value);}}return Result<std::vector<MemoryRecord>>::success(std::move(out));}
Result<MemoryRecord> MemoriaStore::get_by_key(const std::string&k,const std::string&s,const std::string&t)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);auto e=impl_->pinned.get_by_key(k,s,t);if(e)return Result<MemoryRecord>::success(e->record);return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotFound,"lookup key not found");}
Result<TriggerMatchResult> MemoriaStore::match_triggers(const std::vector<std::string>&k,const TriggerFilter&f)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return Result<TriggerMatchResult>::success(impl_->pinned.match_triggers(k,f));}Result<PinnedContextBundle> MemoriaStore::assemble_pinned_context(const PinnedContextRequest&r)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return Result<PinnedContextBundle>::success(impl_->pinned.assemble_pinned_context(r));}
std::vector<std::vector<float>> MemoriaStore::classification_embeddings(
    const std::string& query,const std::vector<std::string>& examples) const {
    EmbeddingAdapter::Ptr adapter;
    {
        std::shared_lock<std::shared_mutex> lock(impl_->mutex);
        if (!impl_->opened) return {};
        adapter=impl_->embedder;
    }
    if (!adapter || !adapter->ready()) return {};
    const auto identity=adapter->effective_identity().canonical_string();
    std::vector<std::vector<float>> vectors;
    vectors.reserve(1+examples.size());
    vectors.push_back(adapter->embed_query(query,EmbeddingTask::Classification));
    for (const auto& example:examples) vectors.push_back(adapter->embed_document(example));
    if (identity!=adapter->effective_identity().canonical_string())
        throw std::runtime_error("embedding identity changed during classification");
    return vectors;
}
Result<SearchResult> MemoriaStore::search(const std::vector<float>&v,const SearchQuery&q)const{auto&x=*impl_;Result<SearchResult> result;RerankerAdapter::Ptr rank;{std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<SearchResult>::error(MemoriaStatus::ErrorNotOpen,"closed");result=x.search_vec(v,q);if(q.use_reranker)rank=x.reranker;}if(result&&rank&&rank->ready()&&!result.value.hits.empty()){auto&hits=result.value.hits;std::vector<std::string>docs;for(const auto&h:hits)docs.push_back(x.schemas.render_record(h.record,RenderMode::Compact));auto rs=rank->score_pairs({},docs);if(rs.size()==hits.size())for(size_t i=0;i<hits.size();++i)hits[i].score=0.75f*rs[i]+0.25f*hits[i].score;std::sort(hits.begin(),hits.end(),[](const auto&a,const auto&b){return a.score>b.score;});}return result;}
Result<SearchResult> MemoriaStore::search(const std::string&t,const SearchQuery&q)const{auto&x=*impl_;EmbeddingAdapter::Ptr adapter;{std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<SearchResult>::error(MemoriaStatus::ErrorNotOpen,"closed");adapter=x.embedder;}std::vector<float> v;if(!q.lexical_only&&adapter&&adapter->ready())v=adapter->embed_query(t,q.task,q.custom_instruction);Result<SearchResult> result;RerankerAdapter::Ptr rank;{std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<SearchResult>::error(MemoriaStatus::ErrorNotOpen,"closed");result=x.search_vec(v,q,t);if(q.use_reranker)rank=x.reranker;}if(result&&v.empty())result.value.lexical_only_mode=true;if(result&&!t.empty()&&rank&&rank->ready()&&!result.value.hits.empty()){auto&hits=result.value.hits;std::vector<std::string>docs;for(const auto&h:hits)docs.push_back(x.schemas.render_record(h.record,RenderMode::Compact));auto rs=rank->score_pairs(t,docs);if(rs.size()==hits.size())for(size_t i=0;i<hits.size();++i)hits[i].score=0.75f*rs[i]+0.25f*hits[i].score;std::sort(hits.begin(),hits.end(),[](const auto&a,const auto&b){return a.score>b.score;});}return result;}
Result<SearchResult> MemoriaStore::search_by_anchor(const SearchQuery&q)const{if(!q.anchor_scope.active())return Result<SearchResult>::error(MemoriaStatus::ErrorInvalidConfig,"anchor scope is empty");GraphQuery g;g.relations=q.anchor_scope.relations;g.direction=q.anchor_scope.direction;g.max_depth=q.anchor_scope.max_hops;g.max_nodes=q.anchor_scope.max_candidates;g.include_start=q.anchor_scope.include_anchors;g.include_archived=q.anchor_scope.allow_non_active;auto t=traverse(q.anchor_scope.anchor_ids,g);if(!t)return Result<SearchResult>::error(t.status,t.error_message);SearchResult out;out.anchor_scope_applied=true;out.anchor_ids=q.anchor_scope.anchor_ids;for(auto& n:t.value.nodes){if(!q.sectors.empty()&&std::find(q.sectors.begin(),q.sectors.end(),n.record.system.sector_id)==q.sectors.end())continue;if(!q.template_ids.empty()&&std::find(q.template_ids.begin(),q.template_ids.end(),n.record.system.template_id)==q.template_ids.end())continue;float score=1.0f/(1.0f+static_cast<float>(n.depth));out.hits.push_back({score,n.record.system.sector_id,AnchorTrace{q.anchor_scope.anchor_ids.front(),static_cast<uint32_t>(n.depth),n.via_relation,n.from_memory_id},n.record});}std::sort(out.hits.begin(),out.hits.end(),[](const auto&a,const auto&b){return a.score>b.score;});if(out.hits.size()>q.top_k)out.hits.resize(q.top_k);return Result<SearchResult>::success(std::move(out));}
Result<RecallResult> MemoriaStore::recall(const RecallRequest&r)const{auto&x=*impl_;EmbeddingAdapter::Ptr adapter;RecallConfig config;{std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<RecallResult>::error(MemoriaStatus::ErrorNotOpen,"closed");adapter=x.embedder;config=x.recall_cfg;}std::vector<float>v;if(r.query_vector.empty()){auto plan=RecallCompiler::compile(r,config);if(plan.run_hybrid_search&&adapter&&adapter->ready())v=adapter->embed_query(plan.normalized_query,plan.embedding_task,plan.custom_instruction);}return x.recall_impl(r,std::move(v));}Result<RecallResult> MemoriaStore::recall_for_scope(const std::string&k,const RecallRequest&r){auto&x=*impl_;std::vector<float>v;RecallConfig config;uint64_t revision=0;auto plan=RecallCompiler::compile(r,x.recall_cfg);{std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<RecallResult>::error(MemoriaStatus::ErrorNotOpen,"closed");config=x.recall_cfg;plan=RecallCompiler::compile(r,config);revision=x.db.store_revision();auto cached=x.frames.get_if_fresh(k,plan.request_signature,revision,[&](const std::string&id){return x.db.get_record_version(id);});if(cached){auto result=cached->result;result.telemetry.frame_cache_hit=true;return Result<RecallResult>::success(std::move(result));}if(!r.query_vector.empty())v=r.query_vector;}if(v.empty()&&plan.run_hybrid_search){EmbeddingAdapter::Ptr adapter;{std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<RecallResult>::error(MemoriaStatus::ErrorNotOpen,"closed");adapter=x.embedder;}if(adapter&&adapter->ready())v=adapter->embed_query(plan.normalized_query,plan.embedding_task,plan.custom_instruction);}auto out=x.recall_impl(r,v);if(out){std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return out;RecallFrame f;f.scope_key=k;f.request_signature=plan.request_signature;f.store_revision=x.db.store_revision();f.topic_id=r.topic_id;f.cached_query_vector=std::move(v);f.result=out.value;for(auto&h:out.value.hits)f.version_stamps[h.record.system.memory_id]=h.record.system.record_version;x.frames.put(std::move(f));}return out;}
std::optional<RecallFrame> MemoriaStore::get_recall_frame(const std::string&k)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return impl_->frames.get(k);}void MemoriaStore::release_recall_scope(const std::string&k){impl_->frames.release_scope(k);}void MemoriaStore::invalidate_recall_scopes(){impl_->frames.mark_all_stale();}
Result<MemoryLink> MemoriaStore::link(const std::string&a,const std::string&b,RelationType rel,const std::string&ep,MutationOrigin o){auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);auto aa=x.load(a),bb=x.load(b);if(!aa||!bb)return Result<MemoryLink>::error(MemoriaStatus::ErrorNotFound,"link endpoint missing");auto ga=x.guard(aa.value,o),gb=x.guard(bb.value,o);if(!ga)return Result<MemoryLink>::error(ga.status,ga.error_message);if(!gb)return Result<MemoryLink>::error(gb.status,gb.error_message);auto la=x.db.find_location(a),lb=x.db.find_location(b);uint32_t origin=0;if(!ep.empty()){auto q=x.db.find_location(ep);if(q)origin=q.value.node_id;}auto r=x.graph.add_edge(la.value.node_id,lb.value.node_id,rel,origin,now_ms());if(!r)return Result<MemoryLink>::error(r.status,r.error_message);if(rel==RelationType::Contradicts){aa.value.system.has_conflict=true;bb.value.system.has_conflict=true;++aa.value.system.record_version;++bb.value.system.record_version;auto xa=x.db.set_has_conflict(a,true,aa.value.system.record_version,now_ms());auto xb=x.db.set_has_conflict(b,true,bb.value.system.record_version,now_ms());if(!xa||!xb)return Result<MemoryLink>::error(!xa?xa.status:xb.status,!xa?xa.error_message:xb.error_message);auto sa=x.shards.update_system_fields(aa.value.system.sector_id,aa.value.system);auto sb=x.shards.update_system_fields(bb.value.system.sector_id,bb.value.system);if(!sa||!sb)return Result<MemoryLink>::error(!sa?sa.status:sb.status,!sa?sa.error_message:sb.error_message);}auto rev=x.db.bump_store_revision();x.invalidate();ChangeEvent ev;ev.kind=EventKind::Linked;ev.memory_id=a;ev.related_id=b;ev.store_revision=rev?rev.value:0;ev.timestamp_ms=now_ms();l.unlock();x.emit(ev);return Result<MemoryLink>::success({a,b,rel,ep,now_ms()});}
Result<bool> MemoriaStore::unlink(const std::string& a, const std::string& b,
                                  RelationType rel, MutationOrigin origin) {
    auto& x = *impl_;
    std::unique_lock<std::shared_mutex> lock(x.mutex);
    auto aa = x.load(a);
    auto bb = x.load(b);
    if (!aa || !bb) return Result<bool>::error(MemoriaStatus::ErrorNotFound, "endpoint missing");
    auto guard = x.guard(aa.value, origin);
    if (!guard) return Result<bool>::error(guard.status, guard.error_message);
    auto la = x.db.find_location(a);
    auto lb = x.db.find_location(b);
    if (!la || !lb) return Result<bool>::error(MemoriaStatus::ErrorNotFound, "endpoint location missing");

    auto result = x.graph.remove_edge(la.value.node_id, lb.value.node_id, rel);
    if (!result || !result.value) return result;
    if (rel == RelationType::Contradicts) {
        auto ca = x.graph.has_any_edge(la.value.node_id, TraverseDirection::Both, relation_bit(rel));
        auto cb = x.graph.has_any_edge(lb.value.node_id, TraverseDirection::Both, relation_bit(rel));
        if (ca && !ca.value) {
            aa.value.system.has_conflict = false;
            aa.value.system.record_version++;
            x.db.set_has_conflict(a, false, aa.value.system.record_version, now_ms());
            x.shards.update_system_fields(aa.value.system.sector_id, aa.value.system);
        }
        if (cb && !cb.value) {
            bb.value.system.has_conflict = false;
            bb.value.system.record_version++;
            x.db.set_has_conflict(b, false, bb.value.system.record_version, now_ms());
            x.shards.update_system_fields(bb.value.system.sector_id, bb.value.system);
        }
    }
    x.invalidate();
    (void)x.db.bump_store_revision();

    ChangeEvent event;
    event.kind = EventKind::Unlinked;
    event.memory_id = a;
    event.related_id = b;
    event.store_revision = x.db.store_revision();
    event.timestamp_ms = now_ms();
    lock.unlock();
    x.emit(event);
    return result;
}
Result<GraphTraverseResult> MemoriaStore::traverse(const std::vector<std::string>&s,const GraphQuery&q)const{std::shared_lock<std::shared_mutex>l(impl_->mutex);if(!impl_->opened)return Result<GraphTraverseResult>::error(MemoriaStatus::ErrorNotOpen,"closed");return impl_->traverse(s,q);}Result<GraphTraverseResult> MemoriaStore::get_supersede_chain(const std::string&id,int d)const{GraphQuery q;q.relations={RelationType::Supersedes};q.direction=TraverseDirection::Both;q.max_depth=d;q.max_nodes=128;q.include_start=true;q.include_archived=true;auto result=traverse({id},q);if(!result)return result;std::vector<std::string> retained_ids;std::vector<GraphNodeHit> retained_nodes;for(auto& node:result.value.nodes)if(node.record.system.lifecycle_status!="archived"){retained_ids.push_back(node.record.system.memory_id);retained_nodes.push_back(std::move(node));}result.value.nodes=std::move(retained_nodes);result.value.edges.erase(std::remove_if(result.value.edges.begin(),result.value.edges.end(),[&](const MemoryLink& edge){return std::find(retained_ids.begin(),retained_ids.end(),edge.source_id)==retained_ids.end()||std::find(retained_ids.begin(),retained_ids.end(),edge.target_id)==retained_ids.end();}),result.value.edges.end());return result;}Result<GraphTraverseResult> MemoriaStore::get_conflicts(const std::string&id)const{GraphQuery q;q.relations={RelationType::Contradicts};q.direction=TraverseDirection::Both;q.max_depth=1;q.max_nodes=64;return traverse({id},q);}
uint64_t MemoriaStore::subscribe_events(EventCallback c){std::lock_guard<std::mutex>l(impl_->event_mutex);auto id=impl_->next_subscription++;impl_->callbacks[id]=std::move(c);return id;}void MemoriaStore::unsubscribe_events(uint64_t id){std::lock_guard<std::mutex>l(impl_->event_mutex);impl_->callbacks.erase(id);}void MemoriaStore::set_reranker(RerankerAdapter::Ptr r){std::unique_lock<std::shared_mutex>l(impl_->mutex);impl_->reranker=std::move(r);}void MemoriaStore::set_recall_config(const RecallConfig&c){std::unique_lock<std::shared_mutex>l(impl_->mutex);impl_->recall_cfg=c;impl_->frames.mark_all_stale();}RecallConfig MemoriaStore::recall_config()const{std::shared_lock<std::shared_mutex>l(impl_->mutex);return impl_->recall_cfg;}const SchemaRegistry& MemoriaStore::schema()const{return impl_->schemas;}std::string MemoriaStore::render_record(const MemoryRecord&r,RenderMode m)const{return impl_->schemas.render_record(r,m);}std::string MemoriaStore::render_records(const std::vector<MemoryRecord>&r,RenderMode m,const std::string&sep)const{std::string s;for(auto&x:r){if(!s.empty())s+=sep;s+=impl_->schemas.render_record(x,m);}return s;}
Result<void> MemoriaStore::rebuild_search_index() {
    auto& x = *impl_;
    std::unique_lock<std::shared_mutex> lock(x.mutex);
    if (!x.opened) return fail(MemoriaStatus::ErrorNotOpen, "closed");

    x.indexes.close();
    const auto directory = std::filesystem::path(x.cfg.storage_dir);
    const auto vector_dir = x.vector_index_dir();
    auto opened = x.embedder && x.embedder->ready()
        ? x.indexes.open((directory / "lexical").string(), vector_dir.string(),
                         x.cfg, x.embedder->effective_dimension())
        : x.indexes.open_lexical_only((directory / "lexical").string(), x.cfg);
    if (!opened) return opened;

    auto locations = x.db.list_locations("", "active");
    if (!locations) return fail(locations.status, locations.error_message);
    for (const auto& location : locations.value) {
        if (location.residency == ResidencyTier::EphemeralRam) continue;
        auto record = x.shards.get_record(location.sector_id, location.memory_id);
        if (!record) continue;
        std::vector<float> embedding;
        if (x.embedder && x.embedder->ready()) {
            auto result = x.document_embedding(location.template_id, record.value);
            if (result) embedding = std::move(result.value);
        }
        auto indexed = x.index_record(record.value, embedding.empty() ? nullptr : &embedding);
        if (!indexed && indexed.status != MemoriaStatus::ErrorDatabaseFull) return indexed;
    }

    x.invalidate();
    ChangeEvent event;
    event.kind = EventKind::IndexRebuilt;
    event.store_revision = x.db.store_revision();
    event.timestamp_ms = now_ms();
    lock.unlock();
    x.emit(event);
    return Result<void>::success();
}
Result<MemoryRecord> MemoriaStore::overwrite(const std::string&id,const Json&p,const std::string&new_tid,MutationOrigin origin){
 auto&x=*impl_;EmbeddingAdapter::Ptr adapter;std::vector<float> embedding;uint64_t expected_version=0;
 {std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotOpen,"closed");auto old=x.load(id);if(!old)return old;if(!active_record(old.value))return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotFound,"record is not active");expected_version=old.value.system.record_version;auto tid=new_tid.empty()?old.value.system.template_id:new_tid;auto m=x.schemas.materialize_and_validate(tid,p);if(!m)return Result<MemoryRecord>::error(m.status,m.error_message);MemoryRecord r=old.value;r.metadata=m.value.metadata;r.llm_content=m.value.llm_content;r.system.template_id=tid;auto*t=x.schemas.find_template(tid);if(!t)return Result<MemoryRecord>::error(MemoriaStatus::ErrorTemplateNotFound,"template missing");r.system.sector_id=default_sector(x.schemas,tid);r.system.layer=t->policy.layer;r.system.epistemic=m.value.resolved_epistemic;auto gov=x.schemas.project_governance(tid,r);r.system.residency=gov.residency;r.system.is_resident_ram=r.system.residency==ResidencyTier::EphemeralRam||r.system.residency==ResidencyTier::PinnedRam;auto g=x.guard(r,origin);if(!g)return Result<MemoryRecord>::error(g.status,g.error_message);if(r.system.residency!=ResidencyTier::EphemeralRam)adapter=x.embedder;if(adapter&&adapter->ready()){auto e=x.document_embedding(tid,r);if(e)embedding=std::move(e.value);}}
 if(adapter&&adapter->ready()&&embedding.empty()){std::shared_lock<std::shared_mutex>l(x.mutex);if(x.indexes.vectors_ready())return Result<MemoryRecord>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding unavailable");}
 auto result=overwrite(id,p,embedding,new_tid,origin);if(!result)return result;if(result.value.system.record_version!=expected_version+1)return result;return result;
}
Result<MemoryRecord> MemoriaStore::overwrite(const std::string&id,const Json&p,const std::vector<float>&v,const std::string&new_tid,MutationOrigin origin){auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotOpen,"closed");auto old=x.load(id);if(!old)return old;if(!active_record(old.value))return Result<MemoryRecord>::error(MemoriaStatus::ErrorNotFound,"record is not active");auto tid=new_tid.empty()?old.value.system.template_id:new_tid;auto m=x.schemas.materialize_and_validate(tid,p);if(!m)return Result<MemoryRecord>::error(m.status,m.error_message);auto r=old.value;r.metadata=m.value.metadata;r.llm_content=m.value.llm_content;r.system.template_id=tid;auto*t=x.schemas.find_template(tid);if(!t)return Result<MemoryRecord>::error(MemoriaStatus::ErrorTemplateNotFound,"template missing");auto old_sector=r.system.sector_id;r.system.sector_id=default_sector(x.schemas,tid);r.system.layer=t->policy.layer;r.system.epistemic=m.value.resolved_epistemic;auto gov=x.schemas.project_governance(tid,r);r.system.residency=gov.residency;r.system.is_resident_ram=r.system.residency==ResidencyTier::EphemeralRam||r.system.residency==ResidencyTier::PinnedRam;auto g=x.guard(r,origin);if(!g)return Result<MemoryRecord>::error(g.status,g.error_message);std::vector<float> emb;const std::vector<float>* ep=v.empty()?nullptr:&v;if(!ep&&r.system.residency!=ResidencyTier::EphemeralRam&&x.embedder&&x.embedder->ready()){auto e=x.document_embedding(tid,r);if(e){emb=std::move(e.value);ep=&emb;}}if(!ep&&r.system.residency!=ResidencyTier::EphemeralRam&&x.indexes.vectors_ready())return Result<MemoryRecord>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding unavailable");if(ep&&x.embedder&&x.embedder->effective_dimension()>0&&static_cast<int32_t>(ep->size())!=x.embedder->effective_dimension())return Result<MemoryRecord>::error(MemoriaStatus::ErrorDimensionMismatch,"embedding dimension mismatch");auto tm=now_ms();r.system.updated_at=tm;++r.system.record_version;auto tx=x.db.begin_transaction();if(!tx)return Result<MemoryRecord>::error(tx.status,tx.error_message);if(old_sector!=r.system.sector_id){auto mv=x.shards.move_record(old_sector,r.system.sector_id,r);if(!mv){x.db.rollback_transaction();return Result<MemoryRecord>::error(mv.status,mv.error_message);}}else if(r.system.residency==ResidencyTier::EphemeralRam){x.shards.remove_record(old_sector,id);}else{auto put=x.shards.put_record(r.system.sector_id,r);if(!put){x.db.rollback_transaction();return Result<MemoryRecord>::error(put.status,put.error_message);}}MemoryLocation ml;ml.memory_id=id;ml.node_id=r.system.node_id;ml.template_id=tid;ml.sector_id=r.system.sector_id;ml.topic_id=topic_of(r);ml.layer=r.system.layer;ml.residency=r.system.residency;ml.searchable=t->policy.searchable;ml.is_pinned=gov.pinned;ml.lifecycle_status="active";ml.epistemic=r.system.epistemic;ml.updated_at=tm;ml.record_version=r.system.record_version;auto up=x.db.upsert_location(ml);if(!up){x.db.rollback_transaction();return Result<MemoryRecord>::error(up.status,up.error_message);}auto rev=x.db.bump_store_revision();if(!rev){x.db.rollback_transaction();return Result<MemoryRecord>::error(rev.status,rev.error_message);}auto co=x.db.commit_transaction();if(!co)return Result<MemoryRecord>::error(co.status,co.error_message);if(old.value.system.residency==ResidencyTier::EphemeralRam){auto it=x.ephemeral.find(id);if(it!=x.ephemeral.end())x.ephemeral_bytes-=it->second.metadata.dump().size()+it->second.llm_content.dump().size();}if(r.system.residency==ResidencyTier::EphemeralRam){x.ephemeral[id]=r;x.ephemeral_bytes+=r.metadata.dump().size()+r.llm_content.dump().size();}else{x.ephemeral.erase(id);x.index_record(r,ep);}x.indexes.remove_entry(old_sector,false,id);if(old.value.system.residency==ResidencyTier::PinnedRam)x.indexes.remove_entry(old_sector,false,id);if(gov.pinned)x.pinned.upsert(r,x.schemas);x.invalidate(id,topic_of(r));ChangeEvent ev;ev.kind=EventKind::Overwritten;ev.memory_id=id;ev.sector_id=r.system.sector_id;ev.template_id=tid;ev.topic_id=topic_of(r);ev.lifecycle_status="active";ev.store_revision=x.db.store_revision();ev.timestamp_ms=tm;l.unlock();x.emit(ev);return Result<MemoryRecord>::success(std::move(r));}
Result<SupersedeResult> MemoriaStore::supersede(const std::string&id,const Json&p,const std::string&tid,MutationOrigin origin){
 auto&x=*impl_;EmbeddingAdapter::Ptr adapter;std::vector<float> embedding;uint64_t expected_version=0;bool embedding_failed=false;
 {std::shared_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<SupersedeResult>::error(MemoriaStatus::ErrorNotOpen,"closed");auto old=x.load(id);if(!old)return Result<SupersedeResult>::error(old.status,old.error_message);if(!active_record(old.value))return Result<SupersedeResult>::error(MemoriaStatus::ErrorNotFound,"record is not active");expected_version=old.value.system.record_version;auto target_tid=tid.empty()?old.value.system.template_id:tid;auto mat=x.schemas.materialize_and_validate(target_tid,p);if(!mat)return Result<SupersedeResult>::error(mat.status,mat.error_message);MemoryRecord fresh;fresh.metadata=mat.value.metadata;fresh.llm_content=mat.value.llm_content;fresh.system.template_id=target_tid;fresh.system.sector_id=default_sector(x.schemas,target_tid);fresh.system.epistemic=mat.value.resolved_epistemic;auto*t=x.schemas.find_template(target_tid);if(!t)return Result<SupersedeResult>::error(MemoriaStatus::ErrorTemplateNotFound,"template missing");fresh.system.layer=t->policy.layer;auto gov=x.schemas.project_governance(target_tid,fresh);fresh.system.residency=gov.residency;if(!can_supersede_epistemic(fresh.system.epistemic,old.value.system.epistemic))return Result<SupersedeResult>::error(MemoriaStatus::ErrorWriteGuardViolation,"replacement epistemic level cannot supersede existing record");if(fresh.system.residency!=ResidencyTier::EphemeralRam)adapter=x.embedder;if(adapter&&adapter->ready()){auto e=x.document_embedding(target_tid,fresh);if(e)embedding=std::move(e.value);else embedding_failed=true;}}
 if(adapter&&adapter->ready()&&embedding.empty())embedding_failed=true;
 if(embedding_failed){std::shared_lock<std::shared_mutex>l(x.mutex);if(x.indexes.vectors_ready())return Result<SupersedeResult>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding unavailable");}
 auto result=supersede(id,p,embedding,tid,origin);if(!result)return result;if(result.value.superseded_record.system.record_version!=expected_version+1)return Result<SupersedeResult>::error(MemoriaStatus::ErrorBusy,"record changed while replacement embedding was computed");return result;
}
Result<SupersedeResult> MemoriaStore::supersede(const std::string&id,const Json&p,const std::vector<float>&v,const std::string&new_tid,MutationOrigin origin){
 auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<SupersedeResult>::error(MemoriaStatus::ErrorNotOpen,"closed");auto old=x.load(id);if(!old)return Result<SupersedeResult>::error(old.status,old.error_message);if(!active_record(old.value))return Result<SupersedeResult>::error(MemoriaStatus::ErrorNotFound,"record is not active");
 auto tid=new_tid.empty()?old.value.system.template_id:new_tid;auto mat=x.schemas.materialize_and_validate(tid,p);if(!mat)return Result<SupersedeResult>::error(mat.status,mat.error_message);MemoryRecord fresh;fresh.metadata=mat.value.metadata;fresh.llm_content=mat.value.llm_content;fresh.system.template_id=tid;fresh.system.sector_id=default_sector(x.schemas,tid);fresh.system.epistemic=mat.value.resolved_epistemic;auto*t=x.schemas.find_template(tid);if(!t)return Result<SupersedeResult>::error(MemoriaStatus::ErrorTemplateNotFound,"template missing");fresh.system.layer=t->policy.layer;auto gov=x.schemas.project_governance(tid,fresh);fresh.system.residency=gov.residency;fresh.system.is_resident_ram=fresh.system.residency==ResidencyTier::EphemeralRam||fresh.system.residency==ResidencyTier::PinnedRam;auto g=x.guard(fresh,origin);if(!g)return Result<SupersedeResult>::error(g.status,g.error_message);if(!can_supersede_epistemic(fresh.system.epistemic,old.value.system.epistemic))return Result<SupersedeResult>::error(MemoriaStatus::ErrorWriteGuardViolation,"replacement epistemic level cannot supersede existing record");
 std::vector<float> emb;const std::vector<float>*ep=v.empty()?nullptr:&v;if(!ep&&fresh.system.residency!=ResidencyTier::EphemeralRam&&x.embedder&&x.embedder->ready()){auto e=x.document_embedding(tid,fresh);if(e){emb=std::move(e.value);ep=&emb;}}if(!ep&&fresh.system.residency!=ResidencyTier::EphemeralRam&&x.indexes.vectors_ready())return Result<SupersedeResult>::error(MemoriaStatus::ErrorEmbeddingFailed,"document embedding unavailable");if(ep&&x.embedder&&x.embedder->effective_dimension()>0&&static_cast<int32_t>(ep->size())!=x.embedder->effective_dimension())return Result<SupersedeResult>::error(MemoriaStatus::ErrorDimensionMismatch,"embedding dimension mismatch");
 std::string nid;uint32_t node=0;auto al=x.db.allocate_ids(t->policy.id_prefix,nid,node);if(!al)return Result<SupersedeResult>::error(al.status,al.error_message);auto tm=now_ms();fresh.system.memory_id=nid;fresh.system.node_id=node;fresh.system.created_at=tm;fresh.system.updated_at=tm;fresh.system.last_reinforced_at=tm;fresh.system.record_version=1;fresh.system.supersede_depth=0;auto previous=old.value;previous.system.lifecycle_status="superseded";previous.system.supersede_depth=1;previous.system.updated_at=tm;++previous.system.record_version;GraphQuery chain_query;chain_query.relations={RelationType::Supersedes};chain_query.direction=TraverseDirection::Both;chain_query.max_depth=128;chain_query.max_nodes=4096;chain_query.include_archived=true;auto chain=x.traverse({id},chain_query);if(!chain)return Result<SupersedeResult>::error(chain.status,chain.error_message);std::vector<MemoryRecord> older_records;std::vector<std::string> auto_archived_ids;for(const auto& node:chain.value.nodes){auto ancestor=node.record;ancestor.system.supersede_depth=static_cast<int32_t>(node.depth+1);ancestor.system.updated_at=tm;++ancestor.system.record_version;if(ancestor.system.lifecycle_status!="archived"&&ancestor.system.supersede_depth>x.cfg.supersede_archive_depth){ancestor.system.lifecycle_status="archived";auto_archived_ids.push_back(ancestor.system.memory_id);}older_records.push_back(std::move(ancestor));}
 auto tx=x.db.begin_transaction();if(!tx)return Result<SupersedeResult>::error(tx.status,tx.error_message);auto put=fresh.system.residency==ResidencyTier::EphemeralRam?Result<void>::success():x.shards.put_record(fresh.system.sector_id,fresh);if(!put){x.db.rollback_transaction();return Result<SupersedeResult>::error(put.status,put.error_message);}auto gl=x.schemas.project_governance(tid,fresh);MemoryLocation ml;ml.memory_id=nid;ml.node_id=node;ml.template_id=tid;ml.sector_id=fresh.system.sector_id;ml.topic_id=topic_of(fresh);ml.layer=fresh.system.layer;ml.residency=fresh.system.residency;ml.searchable=t->policy.searchable;ml.is_pinned=gl.pinned;ml.lifecycle_status="active";ml.supersede_depth=fresh.system.supersede_depth;ml.epistemic=fresh.system.epistemic;ml.updated_at=tm;auto up=x.db.upsert_location(ml);if(!up){x.db.rollback_transaction();if(fresh.system.residency!=ResidencyTier::EphemeralRam)x.shards.remove_record(fresh.system.sector_id,nid);return Result<SupersedeResult>::error(up.status,up.error_message);}auto st=x.db.update_status(id,"superseded",previous.system.supersede_depth,previous.system.record_version,tm);if(!st){x.db.rollback_transaction();return Result<SupersedeResult>::error(st.status,st.error_message);}if(previous.system.residency!=ResidencyTier::EphemeralRam){auto z=x.shards.update_system_fields(previous.system.sector_id,previous.system);if(!z){x.db.rollback_transaction();return Result<SupersedeResult>::error(z.status,z.error_message);}}for(const auto& ancestor:older_records){auto update=x.db.update_status(ancestor.system.memory_id,ancestor.system.lifecycle_status,ancestor.system.supersede_depth,ancestor.system.record_version,tm);if(!update){x.db.rollback_transaction();return Result<SupersedeResult>::error(update.status,update.error_message);}if(ancestor.system.residency!=ResidencyTier::EphemeralRam){auto shard_update=x.shards.update_system_fields(ancestor.system.sector_id,ancestor.system);if(!shard_update){x.db.rollback_transaction();return Result<SupersedeResult>::error(shard_update.status,shard_update.error_message);}}}auto oldloc=x.db.find_location(id);if(!oldloc){x.db.rollback_transaction();return Result<SupersedeResult>::error(oldloc.status,oldloc.error_message);}auto edge=x.graph.add_edge(node,oldloc.value.node_id,RelationType::Supersedes,0,tm);if(!edge){x.db.rollback_transaction();return Result<SupersedeResult>::error(edge.status,edge.error_message);}auto rev=x.db.bump_store_revision();if(!rev){x.db.rollback_transaction();return Result<SupersedeResult>::error(rev.status,rev.error_message);}auto co=x.db.commit_transaction();if(!co)return Result<SupersedeResult>::error(co.status,co.error_message);
 if(fresh.system.residency==ResidencyTier::EphemeralRam){x.ephemeral[nid]=fresh;x.ephemeral_bytes+=fresh.metadata.dump().size()+fresh.llm_content.dump().size();}else{auto ix=x.index_record(fresh,ep);(void)ix;}if(gl.pinned){auto q=x.pinned.upsert(fresh,x.schemas);(void)q;}if(previous.system.residency==ResidencyTier::EphemeralRam)x.ephemeral[id]=previous;else{x.indexes.remove_entry(previous.system.sector_id,false,id);x.pinned.remove(id);(void)x.retry_index_queue(previous.system.sector_id);}for(const auto& ancestor:older_records){if(ancestor.system.lifecycle_status=="archived"){x.indexes.remove_entry(ancestor.system.sector_id,false,ancestor.system.memory_id);x.pinned.remove(ancestor.system.memory_id);}}x.invalidate();SupersedeResult out;out.new_record=std::move(fresh);out.superseded_record=std::move(previous);out.created_edge={id,nid,RelationType::Supersedes,"",tm};out.auto_archived_ids=std::move(auto_archived_ids);ChangeEvent ev;ev.kind=EventKind::Superseded;ev.memory_id=id;ev.related_id=nid;ev.sector_id=out.superseded_record.system.sector_id;ev.template_id=out.superseded_record.system.template_id;ev.topic_id=topic_of(out.superseded_record);ev.lifecycle_status="superseded";ev.store_revision=x.db.store_revision();ev.timestamp_ms=tm;l.unlock();x.emit(ev);return Result<SupersedeResult>::success(std::move(out));
}
Result<DeleteResult> MemoriaStore::archive(const std::string&id,MutationOrigin origin){auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<DeleteResult>::error(MemoriaStatus::ErrorNotOpen,"closed");auto r=x.load(id);if(!r)return Result<DeleteResult>::error(r.status,r.error_message);auto g=x.guard(r.value,origin);if(!g)return Result<DeleteResult>::error(g.status,g.error_message);auto tm=now_ms();auto prev=r.value.system.lifecycle_status;r.value.system.lifecycle_status="archived";r.value.system.updated_at=tm;++r.value.system.record_version;auto tx=x.db.begin_transaction();if(!tx)return Result<DeleteResult>::error(tx.status,tx.error_message);auto u=x.db.update_status(id,"archived",r.value.system.supersede_depth,r.value.system.record_version,tm);if(!u){x.db.rollback_transaction();return Result<DeleteResult>::error(u.status,u.error_message);}if(r.value.system.residency!=ResidencyTier::EphemeralRam){auto z=x.shards.update_system_fields(r.value.system.sector_id,r.value.system);if(!z){x.db.rollback_transaction();return Result<DeleteResult>::error(z.status,z.error_message);}}auto rev=x.db.bump_store_revision();if(!rev){x.db.rollback_transaction();return Result<DeleteResult>::error(rev.status,rev.error_message);}auto co=x.db.commit_transaction();if(!co)return Result<DeleteResult>::error(co.status,co.error_message);if(r.value.system.residency==ResidencyTier::EphemeralRam)x.ephemeral[id]=r.value;else{x.indexes.remove_entry(r.value.system.sector_id,false,id);x.pinned.remove_sector(r.value.system.sector_id);(void)x.retry_index_queue(r.value.system.sector_id);}x.invalidate(id,topic_of(r.value));ChangeEvent ev;ev.kind=EventKind::Archived;ev.memory_id=id;ev.sector_id=r.value.system.sector_id;ev.template_id=r.value.system.template_id;ev.topic_id=topic_of(r.value);ev.lifecycle_status="archived";ev.store_revision=x.db.store_revision();ev.timestamp_ms=tm;l.unlock();x.emit(ev);DeleteResult d;d.memory_id=id;d.sector_id=r.value.system.sector_id;d.previous_status=prev;d.new_status="archived";return Result<DeleteResult>::success(std::move(d));}
Result<DeleteResult> MemoriaStore::remove(const std::string&id,MutationOrigin origin){auto&x=*impl_;std::unique_lock<std::shared_mutex>l(x.mutex);if(!x.opened)return Result<DeleteResult>::error(MemoriaStatus::ErrorNotOpen,"closed");auto loc=x.db.find_location(id);if(!loc)return Result<DeleteResult>::error(loc.status,loc.error_message);auto r=x.load(id);if(!r)return Result<DeleteResult>::error(r.status,r.error_message);auto g=x.guard(r.value,origin);if(!g)return Result<DeleteResult>::error(g.status,g.error_message);auto prev=loc.value.lifecycle_status;auto tx=x.db.begin_transaction();if(!tx)return Result<DeleteResult>::error(tx.status,tx.error_message);auto rm=x.db.remove_location(id);if(!rm){x.db.rollback_transaction();return Result<DeleteResult>::error(rm.status,rm.error_message);}if(r.value.system.residency!=ResidencyTier::EphemeralRam){auto sh=x.shards.remove_record(r.value.system.sector_id,id);if(!sh||!sh.value){x.db.rollback_transaction();return Result<DeleteResult>::error(sh?MemoriaStatus::ErrorNotFound:sh.status,sh?"record missing from shard":sh.error_message);}}auto rev=x.db.bump_store_revision();if(!rev){x.db.rollback_transaction();return Result<DeleteResult>::error(rev.status,rev.error_message);}auto co=x.db.commit_transaction();if(!co)return Result<DeleteResult>::error(co.status,co.error_message);if(r.value.system.residency==ResidencyTier::EphemeralRam){auto it=x.ephemeral.find(id);if(it!=x.ephemeral.end()){x.ephemeral_bytes-=it->second.metadata.dump().size()+it->second.llm_content.dump().size();x.ephemeral.erase(it);}}else{x.indexes.remove_entry(r.value.system.sector_id,false,id);x.pinned.remove_sector(r.value.system.sector_id);(void)x.retry_index_queue(r.value.system.sector_id);}x.invalidate(id,topic_of(r.value));ChangeEvent ev;ev.kind=EventKind::Removed;ev.memory_id=id;ev.sector_id=r.value.system.sector_id;ev.template_id=r.value.system.template_id;ev.topic_id=topic_of(r.value);ev.lifecycle_status="removed";ev.store_revision=x.db.store_revision();ev.timestamp_ms=now_ms();l.unlock();x.emit(ev);DeleteResult d;d.memory_id=id;d.sector_id=r.value.system.sector_id;d.previous_status=prev;d.new_status="removed";return Result<DeleteResult>::success(std::move(d));}
size_t MemoriaStore::sector_search_budget(const std::string& sector) const {
    std::shared_lock<std::shared_mutex> lock(impl_->mutex);
    return impl_->cfg.sector_search_budget(sector);
}
Result<void> MemoriaStore::enqueue_unconsolidated_episode(const EpisodeQueueEntry& entry) {
    std::unique_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return Result<void>::error(MemoriaStatus::ErrorNotOpen, "closed");
    return impl_->db.enqueue_episode_consolidation(entry);
}
Result<void> MemoriaStore::mark_episode_consolidation_state(const std::string& episode_id,
                                                            const std::string& state) {
    std::unique_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return Result<void>::error(MemoriaStatus::ErrorNotOpen, "closed");
    return impl_->db.mark_episode_consolidation_state(episode_id, state);
}
std::optional<EpisodeQueueEntry> MemoriaStore::next_unconsolidated_episode() const {
    std::shared_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return std::nullopt;
    return impl_->db.next_unassociated_episode();
}
std::string MemoriaStore::latest_consolidated_episode_id() const {
    std::shared_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return {};
    return impl_->db.latest_episode_queue_id();
}
std::vector<std::string> MemoriaStore::episodes_exceeding_retention(size_t max_active) const {
    std::shared_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return {};
    return impl_->db.episode_queue_ids_exceeding(max_active);
}
Result<std::vector<std::string>> MemoriaStore::archive_expired_episodes(int64_t now_ms, int64_t ttl_ms) {
    if (ttl_ms <= 0) return Result<std::vector<std::string>>::success({});
    std::vector<std::string> expired;
    {
        std::shared_lock<std::shared_mutex> l(impl_->mutex);
        if (!impl_->opened) return Result<std::vector<std::string>>::error(MemoriaStatus::ErrorNotOpen, "closed");
        expired = impl_->db.episode_ids_expired(now_ms, ttl_ms);
    }
    std::vector<std::string> archived;
    for (const auto& id : expired) {
        auto ar = archive(id, MutationOrigin::System);
        if (ar.ok()) {
            (void)mark_episode_consolidation_state(id, "archived");
            archived.push_back(id);
        }
    }
    if (!archived.empty()) {
        (void)flush();
    }
    return Result<std::vector<std::string>>::success(std::move(archived));
}
size_t MemoriaStore::active_episode_count() const {
    std::shared_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return 0;
    return impl_->db.active_episode_queue_count();
}
Result<RecallResult> MemoriaStore::search_episodes(const std::string& query_text,
                                                   size_t max_hits,
                                                   float min_score,
                                                   size_t token_budget) const {
    std::shared_lock<std::shared_mutex> l(impl_->mutex);
    if (!impl_->opened) return Result<RecallResult>::error(MemoriaStatus::ErrorNotOpen, "closed");
    const auto start = Clock::now();
    RecallResult out;
    out.telemetry.lexical_only_mode = true;
    out.telemetry.compiled_query = query_text;
    if (query_text.empty() || max_hits == 0) {
        out.grounding.status = GroundingStatus::Empty;
        out.grounding.reason = "empty_query";
        return Result<RecallResult>::success(std::move(out));
    }

    auto locs = impl_->db.list_locations("episode", "active_deep");
    if (!locs) return Result<RecallResult>::error(locs.status, locs.error_message);
    if (locs.value.empty()) {
        out.grounding.status = GroundingStatus::Empty;
        out.grounding.reason = "no_active_episodes";
        return Result<RecallResult>::success(std::move(out));
    }

    LexicalIndex idx;
    auto open_r = idx.open(":memory:");
    if (!open_r) return Result<RecallResult>::error(open_r.status, open_r.error_message);

    std::unordered_map<std::string, MemoryRecord> recs;
    for (const auto& loc : locs.value) {
        auto rr = impl_->load(loc.memory_id);
        if (!rr || rr.value.system.has_conflict) continue;
        const auto& rec = rr.value;
        if (!rec.metadata.value("inject_to_llm", true)) continue;
        std::string doc = rec.llm_content.value("title", std::string()) + ": " +
                          rec.llm_content.value("summary", std::string());
        if (rec.llm_content.contains("events") && rec.llm_content.at("events").is_array()) {
            for (const auto& ev : rec.llm_content.at("events")) {
                if (ev.is_string() && !ev.get<std::string>().empty()) {
                    doc += " | " + ev.get<std::string>();
                }
            }
        }
        auto up = idx.upsert_document(rec.system.memory_id, "episode", doc);
        if (up) recs.emplace(rec.system.memory_id, std::move(rr.value));
    }

    if (recs.empty()) {
        out.grounding.status = GroundingStatus::Empty;
        out.grounding.reason = "no_active_episodes";
        return Result<RecallResult>::success(std::move(out));
    }

    auto sr = idx.search_bm25(query_text, {"episode"}, std::max<size_t>(max_hits * 4, max_hits));
    if (!sr) return Result<RecallResult>::error(sr.status, sr.error_message);
    out.telemetry.extracted_identifiers = sr.value.analysis.hard_identifiers;
    out.telemetry.oov_identifiers = sr.value.analysis.oov_identifiers;
    out.telemetry.background_count = recs.size();

    size_t tokens_used = 0;
    for (const auto& cand : sr.value.hits) {
        if (cand.bm25_normalized < min_score) continue;
        auto it = recs.find(cand.memory_id);
        if (it == recs.end()) continue;
        RecallHit hit;
        hit.channel = RecallChannel::HybridSearch;
        hit.score = cand.bm25_normalized;
        hit.signals.lexical = cand.bm25_normalized;
        hit.signals.identifier_coverage = cand.identifier_coverage;
        hit.signals.final_score = cand.bm25_normalized;
        hit.record = it->second;
        hit.rendered_line = impl_->schemas.render_record(hit.record, RenderMode::Compact);
        hit.estimated_tokens = PinnedSectorCache::estimate_tokens(hit.rendered_line);
        if (token_budget > 0 && !out.hits.empty() && tokens_used + hit.estimated_tokens > token_budget) {
            break;
        }
        tokens_used += hit.estimated_tokens;
        out.hits.push_back(std::move(hit));
        if (out.hits.size() >= max_hits) break;
    }

    out.telemetry.total_tokens_used = tokens_used;
    GroundingInput gi;
    gi.hits = &out.hits;
    gi.extracted_identifiers = &out.telemetry.extracted_identifiers;
    gi.oov_identifiers = &out.telemetry.oov_identifiers;
    gi.background_count = out.telemetry.background_count;
    gi.lexical_only_mode = true;
    out.grounding = GroundingEvaluator::evaluate(gi, impl_->recall_cfg);
    if (!out.hits.empty() && out.grounding.status == GroundingStatus::Insufficient) {
        const auto& top = out.hits.front();
        if (out.telemetry.oov_identifiers.empty() &&
            top.score >= min_score &&
            top.signals.identifier_coverage >= impl_->recall_cfg.min_identifier_coverage) {
            out.grounding.status = GroundingStatus::Grounded;
            out.grounding.reason = "episode_lexical_match";
            out.grounding.has_verified_evidence = true;
        }
    }
    out.telemetry.elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
    return Result<RecallResult>::success(std::move(out));
}

MemoriaStats MemoriaStore::stats()const{std::shared_lock<std::shared_mutex>l(impl_->mutex);MemoriaStats s;if(impl_->db.is_open())impl_->db.fill_stats(s);s.read_only_mode=impl_->read_only;s.lexical_only_mode=impl_->lexical_only;s.pinned_ram_budget_bytes=impl_->cfg.pinned_cache.global_ram_budget_bytes;auto p=impl_->pinned.stats();s.pinned_ram_bytes=p.total_ram_bytes;s.pinned_records_count=p.entry_count;s.pinned_sectors=p.active_sectors;s.ephemeral_records_count=impl_->ephemeral.size();s.ephemeral_ram_bytes=impl_->ephemeral_bytes;s.search_index_ram_bytes=impl_->indexes.estimated_ram_bytes();auto g=impl_->graph.stats();s.total_graph_edges=g.total_directed_edges;s.total_csr_chunks=g.total_chunks;return s;}

} // namespace simulacrum::memoria
