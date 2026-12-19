#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include <utility>
namespace simulacrum::consilium::intentio {
PipelineDefinitions parse_pipeline_definitions(const std::string& text){return parse_definitions(text);}
namespace {
PipelineDefinitions catalog(PipelineDefinitions defs){
    // The retriever owns the payload. Keep only link identities in the pipeline.
    for(auto& record:defs.records){
        IntentRecord identity;
        identity.key=std::move(record.key);
        identity.pack_id=std::move(record.pack_id);
        record=std::move(identity);
    }
    return defs;
}
std::shared_ptr<IIntentRetriever> standalone_store(const PipelineDefinitions& defs,EmbeddingAdapter::Ptr adapter){
    auto store=std::make_shared<InMemoryIntentRetriever>(std::move(adapter),defs.config);
    std::map<std::string,std::vector<IntentRecord>> groups;
    for(const auto& record:defs.records)groups[record.pack_id].push_back(record);
    for(const auto& pack:defs.packs)store->upsert_group(pack,groups[pack.pack_id]);
    return store;
}
}
IntentPipeline::IntentPipeline(PipelineDefinitions d,EmbeddingAdapter::Ptr adapter)
 :defs_(std::make_shared<PipelineDefinitions>(catalog(d))),
  retriever_(standalone_store(d,std::move(adapter))),recognizer_(retriever_,defs_),
  emitter_(defs_->packs,defs_->config.emit){
    emitter_.default_profile_=defs_->config.profile;
}
IntentPipeline::IntentPipeline(PipelineDefinitions d,std::shared_ptr<IIntentRetriever> retriever)
 :defs_(std::make_shared<PipelineDefinitions>(catalog(std::move(d)))),retriever_(std::move(retriever)),
 recognizer_(retriever_,defs_),emitter_(defs_->packs,defs_->config.emit){
 emitter_.default_profile_=defs_->config.profile;
 for(const auto& p:defs_->packs)if(p.ram_budget_bytes)retriever_->check_budget(p.pack_id,p.ram_budget_bytes);
 for(const auto& p:defs_->packs)if(p.read_only)retriever_->protect_group(p.pack_id);
 // Injected stores are already provisioned. Only explicit imports may replace records.
}
PipelineResult IntentPipeline::process(const IntentQuery& q) const {PipelineResult r;r.intent=recognizer_.process(q);if(r.intent.status==IntentStatus::Success)r.emission=emitter_.emit(r.intent);

 if(defs_->config.emit.write_diagnostics_to_state){
 r.intent.state.set("emit.count",std::to_string(r.emission.intentions.size()));
 }
 return r;}
}
