#include "backends/llama_cpp/llama_embedding_instance.hpp"
#include "backends/llama_cpp/llama_tokenizer.hpp"
#include "primitive/file_utils.hpp"

#include "llama.h"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace simulacrum::machina {
namespace {
EmbeddingPooling pooling_from_llama(enum llama_pooling_type pooling) {
    switch (pooling) {
        case LLAMA_POOLING_TYPE_NONE: return EmbeddingPooling::None;
        case LLAMA_POOLING_TYPE_MEAN: return EmbeddingPooling::Mean;
        case LLAMA_POOLING_TYPE_CLS: return EmbeddingPooling::Cls;
        case LLAMA_POOLING_TYPE_LAST: return EmbeddingPooling::Last;
        case LLAMA_POOLING_TYPE_RANK: return EmbeddingPooling::Rank;
        default: return EmbeddingPooling::Unspecified;
    }
}
OperationStatus validate_tokens(const std::vector<int32_t>& tokens, const LlamaContext& ctx, std::string& error) {
    if (tokens.empty()) { error="Tokenizing embedding text produced 0 tokens"; return OperationStatus::ErrorInternal; }
    const size_t limit=llama_get_causal_attn(ctx.raw_ctx())?ctx.n_batch():std::min(ctx.n_batch(),ctx.n_ubatch());
    if(tokens.size()>ctx.n_ctx_seq()||tokens.size()>limit){error="Embedding input exceeds actual context or batch capacity";return OperationStatus::ErrorTokenLimit;}
    return OperationStatus::Success;
}
OperationStatus emit_embedding(LlamaContext& ctx,int32_t dim,const std::vector<int32_t>& tokens,const PreparedRequest& req,IEventSink& sink,std::string& error){
    const int32_t status=ctx.decode_embedding(tokens);
    if(status!=0){const bool capacity=status==1||status==-2;error=capacity?"Embedding input exceeds actual context or batch capacity":"llama_decode failed for embedding input (status "+std::to_string(status)+")";return capacity?OperationStatus::ErrorTokenLimit:OperationStatus::ErrorInternal;}
    const float* values=llama_get_embeddings_seq(ctx.raw_ctx(),0);
    if(!values){error="Model/context produced no sequence embedding; verify pooling configuration";return OperationStatus::ErrorUnsupportedFeature;}
    GenerateEvent ev;ev.kind=EventKind::EmbeddingReady;ev.modality=Modality::Embedding;ev.request_id=req.request_id;ev.batch_index=req.batch_index;ev.payload=EmbeddingData{values,static_cast<size_t>(dim),nullptr};sink.emit(ev);return OperationStatus::Success;
}
void emit_cancelled(const PreparedRequest& req, IEventSink& sink) {
    GenerateEvent event;
    event.kind = EventKind::Cancelled;
    event.modality = Modality::Embedding;
    event.request_id = req.request_id;
    event.batch_index = req.batch_index;
    sink.emit(event);
}
}
LlamaEmbeddingInstance::LlamaEmbeddingInstance(std::shared_ptr<LlamaModel> model,std::unique_ptr<LlamaContext> context,std::string id,std::string version,int32_t dim,EmbeddingPooling pooling):model_(std::move(model)),context_(std::move(context)),model_id_(std::move(id)),model_version_(std::move(version)),dimension_(dim),pooling_(pooling){}
ModelCapabilities LlamaEmbeddingInstance::capabilities()const{ModelCapabilities c;c.multi_sequence=true;c.native_batch=true;return c;}
OperationStatus LlamaEmbeddingInstance::execute(const PreparedRequest& req,IEventSink& sink,std::string& error){
 if(!model_||!context_||!context_->valid()){error="llama_cpp embedding instance is not ready";return OperationStatus::ErrorNotReady;}if(req.is_aborted()||sink.is_aborted())return OperationStatus::Success;
 const auto* text=std::get_if<TextInput>(&req.input);if(!text){error="llama_cpp Embedding requires TextInput";return OperationStatus::ErrorInvalidInput;}if(dimension_<=0){error="Model reported invalid embedding dimension";return OperationStatus::ErrorUnsupportedModality;}
 LlamaTokenizer tokenizer(model_);const auto tokens=tokenizer.tokenize(text->render(),true,true);const auto status=validate_tokens(tokens,*context_,error);if(status!=OperationStatus::Success)return status;return emit_embedding(*context_,dimension_,tokens,req,sink,error);
}
OperationStatus LlamaEmbeddingInstance::execute_batch(const std::vector<PreparedSlot>& slots,bool fail_fast,std::vector<OperationStatus>& statuses,std::vector<std::string>& errors){
 statuses.assign(slots.size(),OperationStatus::Success);errors.assign(slots.size(),{});if(slots.empty())return OperationStatus::Success;if(!model_||!context_||!context_->valid())return OperationStatus::ErrorNotReady;if(dimension_<=0){std::fill(statuses.begin(),statuses.end(),OperationStatus::ErrorUnsupportedModality);std::fill(errors.begin(),errors.end(),"Model reported invalid embedding dimension");return OperationStatus::Success;}
 struct Item{size_t index;std::vector<int32_t> tokens;};LlamaTokenizer tokenizer(model_);std::vector<Item> ready;bool failed=false;
 for(size_t i=0;i<slots.size();++i){const auto& req=slots[i].request;auto* sink=slots[i].sink;if(!sink){statuses[i]=OperationStatus::ErrorInternal;errors[i]="Missing event sink for embedding slot";failed=true;if(fail_fast)continue;continue;}if(req.is_aborted()||sink->is_aborted()){emit_cancelled(req,*sink);continue;}if(fail_fast&&failed){emit_cancelled(req,*sink);continue;}const auto* text=std::get_if<TextInput>(&req.input);if(!text){statuses[i]=OperationStatus::ErrorInvalidInput;errors[i]="llama_cpp Embedding requires TextInput";failed=true;continue;}auto tokens=tokenizer.tokenize(text->render(),true,true);std::string error;const auto status=validate_tokens(tokens,*context_,error);if(status!=OperationStatus::Success){statuses[i]=status;errors[i]=std::move(error);failed=true;continue;}ready.push_back({i,std::move(tokens)});}
 const size_t token_limit=llama_get_causal_attn(context_->raw_ctx())?context_->n_batch():std::min(context_->n_batch(),context_->n_ubatch());const size_t budget=std::min<size_t>(token_limit,context_->n_ctx());const size_t seq_limit=context_->n_seq_max();size_t begin=0;
 while(begin<ready.size()){if(fail_fast&&failed){for(size_t k=begin;k<ready.size();++k)emit_cancelled(slots[ready[k].index].request,*slots[ready[k].index].sink);break;}size_t end=begin,total=0;while(end<ready.size()&&end-begin<seq_limit){const auto count=ready[end].tokens.size();if(end>begin&&count>budget-total)break;total+=count;++end;}if(end==begin){const auto i=ready[begin].index;statuses[i]=OperationStatus::ErrorTokenLimit;errors[i]="Embedding batch exceeds actual context capacity";failed=true;emit_cancelled(slots[i].request,*slots[i].sink);++begin;continue;}
 if(end-begin==1){const auto i=ready[begin].index;std::string error;const auto status=emit_embedding(*context_,dimension_,ready[begin].tokens,slots[i].request,*slots[i].sink,error);if(status!=OperationStatus::Success){statuses[i]=status;errors[i]=std::move(error);failed=true;}begin=end;continue;}
 std::vector<std::vector<int32_t>> seqs;for(size_t k=begin;k<end;++k)seqs.push_back(ready[k].tokens);const int32_t batch_status=context_->decode_embedding_batch(seqs);std::vector<const float*> values(end-begin,nullptr);bool ok=batch_status==0;if(ok)for(size_t s=0;s<values.size();++s){values[s]=llama_get_embeddings_seq(context_->raw_ctx(),static_cast<llama_seq_id>(s));if(!values[s]){ok=false;break;}}
 if(ok){for(size_t s=0;s<values.size();++s){const auto i=ready[begin+s].index;GenerateEvent ev;ev.kind=EventKind::EmbeddingReady;ev.modality=Modality::Embedding;ev.request_id=slots[i].request.request_id;ev.batch_index=slots[i].request.batch_index;ev.payload=EmbeddingData{values[s],static_cast<size_t>(dimension_),nullptr};slots[i].sink->emit(ev);}}
 else for(size_t k=begin;k<end;++k){if(fail_fast&&failed){const auto idx=ready[k].index;emit_cancelled(slots[idx].request,*slots[idx].sink);continue;}const auto i=ready[k].index;std::string error;const auto status=emit_embedding(*context_,dimension_,ready[k].tokens,slots[i].request,*slots[i].sink,error);if(status!=OperationStatus::Success){statuses[i]=status;errors[i]=std::move(error);failed=true;}}
 begin=end;}
 return OperationStatus::Success;
}
Result<std::unique_ptr<IModelInstance>> create_llama_embedding_instance(std::shared_ptr<LlamaModel> model,const ModelConfig& cfg,const LlamaContextConfig& cfg_ctx){
 if(!model||!model->raw()) {
  return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelLoadFailed,"llama_cpp model is null");
 }
 auto context=std::make_unique<LlamaContext>(model,cfg_ctx);
 if(!context->valid()) {
  return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorContextCreateFailed,"Failed to create embedding context for model: "+model->path());
 }
 const int32_t dim=model->n_embd_out();if(dim<=0)return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorUnsupportedModality,"Model reports invalid embedding output dimension: "+model->path());const int32_t expected=cfg.embedding_params().dimensions;if(expected>0&&expected!=dim)return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorInvalidConfig,"embedding.dimensions does not match model output dimension");
 std::string id=model->metadata("general.name");if(id.empty())id=utils::canonical_model_key(model->path());const std::string declared=model->metadata("general.version");std::error_code ec;const auto size=std::filesystem::file_size(model->path(),ec);const std::string version=(declared.empty()?"gguf-version=unknown":"gguf-version="+declared)+";file-size="+(ec?"unknown":std::to_string(size))+";mtime="+std::to_string(utils::file_mtime(model->path()));const auto pooling=pooling_from_llama(llama_pooling_type(context->raw_ctx()));
 return Result<std::unique_ptr<IModelInstance>>::success(std::make_unique<LlamaEmbeddingInstance>(std::move(model),std::move(context),std::move(id),version,dim,pooling));
}
} // namespace simulacrum::machina
