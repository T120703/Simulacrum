#include "backends/llama_cpp/llama_llm_instance.hpp"
#include "backends/llama_cpp/llama_batch_scheduler.hpp"
#include "backends/llama_cpp/llama_tokenizer.hpp"
#include "primitive/file_utils.hpp"
#include "primitive/prompt_cache.hpp"

#include "chat.h"
#include "llama.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <queue>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace simulacrum::machina {
namespace {
using Clock=std::chrono::steady_clock;constexpr std::string_view kOpen="<think>",kClose="</think>";
bool ends_open(const std::string& s){size_t e=s.size();while(e&&(s[e-1]==' '||s[e-1]=='\n'||s[e-1]=='\r'||s[e-1]=='\t'))--e;return e>=kOpen.size()&&s.compare(e-kOpen.size(),kOpen.size(),kOpen)==0;}
bool starts_thinking(const PreparedRequest& req,const std::string& prompt){const auto* chat=std::get_if<ChatInput>(&req.input);const auto cont=chat?chat->continue_final_message:std::string("none");if(req.model_config.llm_params().thinking_mode=="disabled"&&cont!="reasoning")return false;if(ends_open(prompt))return true;if(chat&&!chat->messages.empty()&&chat->messages.back().role=="assistant"&&cont!="none"&&chat->messages.back().content.empty()&&!chat->messages.back().reasoning_content.empty()){const auto open=prompt.rfind(kOpen),close=prompt.rfind(kClose);return open!=std::string::npos&&(close==std::string::npos||close<open);}return false;}
bool emit_piece(IEventSink& sink,const PreparedRequest& req,bool&,std::string&,const std::string& piece,int32_t token){GenerateEvent e;e.kind=EventKind::TextDelta;e.modality=Modality::Llm;e.request_id=req.request_id;e.batch_index=req.batch_index;e.payload=TextDeltaData{piece,token};return sink.emit(e);}
void flush_thinking(IEventSink&,const PreparedRequest&,bool&,std::string&) {}
std::vector<llama_token> banned_ids(const LlamaTokenizer& tok,const std::vector<std::string>& words){std::vector<llama_token> ids;for(const auto& word:words){if(word.empty())throw std::runtime_error("banned_tokens entries must not be empty");auto tokens=tok.tokenize(word,false,true);if(tokens.empty())throw std::runtime_error("unable to tokenize banned_tokens entry");for(auto id:tokens)ids.push_back(id);}std::sort(ids.begin(),ids.end());ids.erase(std::unique(ids.begin(),ids.end()),ids.end());return ids;}
void completed(IEventSink& sink,const PreparedRequest& req,FinishReason why){GenerateEvent e;e.kind=EventKind::Completed;e.modality=Modality::Llm;e.request_id=req.request_id;e.batch_index=req.batch_index;e.payload=CompletedData{why,{}};sink.emit(e);}
void prompt_ready(IEventSink& sink,const PreparedRequest& req,size_t tokens,size_t reused){GenerateEvent e;e.kind=EventKind::PromptReady;e.modality=Modality::Llm;e.request_id=req.request_id;e.batch_index=req.batch_index;e.payload=PromptReadyData{tokens,reused};sink.emit(e);}
}
LlamaLlmInstance::LlamaLlmInstance(std::shared_ptr<LlamaModel> model,LlamaContextConfig cfg):model_(std::move(model)),ctx_cfg_(std::move(cfg)){}
ModelCapabilities LlamaLlmInstance::capabilities()const{ModelCapabilities c;c.kv_sessions=true;c.state_snapshot=true;c.multi_sequence=true;c.native_batch=true;c.grammar_gbnf=true;c.banned_tokens=true;c.streaming_output=true;c.sampler_modes={"standard","greedy","mirostat_v2","dry"};return c;}
std::string LlamaLlmInstance::model_id()const{return model_?model_->path():std::string{};}
std::string LlamaLlmInstance::apply_chat_template(const LlamaModel& model,const LlmParams& llm,const ChatInput& chat,const std::vector<ChatMessage>& messages,bool add_assistant){std::string over=llm.chat_template;if(over=="model"||over=="auto")over.clear();auto tmpls=common_chat_templates_init(model.raw(),over);common_chat_templates_inputs in;in.add_generation_prompt=add_assistant;in.enable_thinking=llm.thinking_mode!="disabled";in.reasoning_format=common_reasoning_format_from_name(llm.reasoning_format);in.parallel_tool_calls=chat.parallel_tool_calls;in.force_pure_content=chat.force_pure_content;in.chat_template_kwargs=chat.chat_template_kwargs;if(chat.tool_choice=="auto")in.tool_choice=COMMON_CHAT_TOOL_CHOICE_AUTO;else if(chat.tool_choice=="required")in.tool_choice=COMMON_CHAT_TOOL_CHOICE_REQUIRED;else if(chat.tool_choice=="none")in.tool_choice=COMMON_CHAT_TOOL_CHOICE_NONE;else throw std::runtime_error("invalid tool_choice");if(chat.continue_final_message=="none")in.continue_final_message=COMMON_CHAT_CONTINUATION_NONE;else if(chat.continue_final_message=="auto")in.continue_final_message=COMMON_CHAT_CONTINUATION_AUTO;else if(chat.continue_final_message=="reasoning")in.continue_final_message=COMMON_CHAT_CONTINUATION_REASONING;else if(chat.continue_final_message=="content")in.continue_final_message=COMMON_CHAT_CONTINUATION_CONTENT;else throw std::runtime_error("invalid continue_final_message");for(const auto& m:messages){common_chat_msg x;x.role=m.role;x.content=m.content;x.reasoning_content=m.reasoning_content;x.tool_name=m.tool_name;x.tool_call_id=m.tool_call_id;for(const auto& c:m.tool_calls)x.tool_calls.push_back({c.name,c.arguments,c.id});in.messages.push_back(std::move(x));}for(const auto& t:chat.tools)in.tools.push_back({t.name,t.description,t.parameters});return common_chat_templates_apply(tmpls.get(),in).prompt.str();}
void LlamaLlmInstance::evict_expired(const SessionConfig& cfg){if(!cfg.idle_timeout_sec)return;const auto now=Clock::now();for(auto it=sessions_.begin();it!=sessions_.end();)if(now-it->second->last_used>=std::chrono::seconds(cfg.idle_timeout_sec)){auto p=eviction_pos_.find(it->first);if(p!=eviction_pos_.end()){eviction_order_.erase(p->second);eviction_pos_.erase(p);}it=sessions_.erase(it);}else++it;}
void LlamaLlmInstance::evict_if_needed(const SessionConfig& cfg){if(cfg.eviction==SessionConfig::EvictionPolicy::None)return;const size_t max=cfg.max_active_sessions?cfg.max_active_sessions:3;while(sessions_.size()>=max&&!eviction_order_.empty()){auto victim=eviction_order_.back();eviction_order_.pop_back();eviction_pos_.erase(victim);sessions_.erase(victim);}}
void LlamaLlmInstance::touch_order(const std::string& key,bool fresh,const SessionConfig& cfg){if(cfg.eviction==SessionConfig::EvictionPolicy::FIFO&&!fresh)return;auto it=eviction_pos_.find(key);if(it!=eviction_pos_.end())eviction_order_.erase(it->second);eviction_order_.push_front(key);eviction_pos_[key]=eviction_order_.begin();}
Result<LlamaLlmInstance::SessionSlot*> LlamaLlmInstance::get_or_create_session(const std::string& id,const SessionConfig& cfg){evict_expired(cfg);auto it=sessions_.find(id);if(it==sessions_.end()){evict_if_needed(cfg);auto slot=std::make_unique<SessionSlot>();slot->context=std::make_unique<LlamaContext>(model_,ctx_cfg_);if(!slot->context->valid())return Result<SessionSlot*>::error(OperationStatus::ErrorContextCreateFailed,"Failed to create llama.cpp context");auto* raw=slot.get();sessions_.emplace(id,std::move(slot));touch_order(id,true,cfg);raw->last_used=Clock::now();return Result<SessionSlot*>::success(raw);}touch_order(id,false,cfg);it->second->last_used=Clock::now();return Result<SessionSlot*>::success(it->second.get());}
void LlamaLlmInstance::reset_session(const std::string& id){auto it=sessions_.find(id);if(it!=sessions_.end()){it->second->context->clear_kv();it->second->kv_tokens.clear();}}
void LlamaLlmInstance::reset_all_sessions(){for(auto& item:sessions_){item.second->context->clear_kv();item.second->kv_tokens.clear();}}
OperationStatus LlamaLlmInstance::execute(const PreparedRequest& req,IEventSink& sink,std::string& error){
 if(!model_||!model_->raw()){error="llama_cpp LLM instance is not ready";return OperationStatus::ErrorNotReady;}if(req.is_aborted()||sink.is_aborted()){completed(sink,req,FinishReason::Cancelled);return OperationStatus::Success;}auto sr=get_or_create_session(req.session_id,req.env_config.session);if(!sr){error=std::move(sr.error_message);return sr.status;}auto& session=*sr.value;
 try{const auto started=Clock::now();std::string prompt;const auto* chat=std::get_if<ChatInput>(&req.input);if(chat)prompt=apply_chat_template(*model_,req.model_config.llm_params(),*chat,chat->messages,true);else if(auto* text=std::get_if<TextInput>(&req.input))prompt=text->render();else{error="llama_cpp LLM requires TextInput or ChatInput";return OperationStatus::ErrorInvalidInput;}
 LlamaTokenizer tok(model_);auto tokens=tok.tokenize(prompt,chat==nullptr,true);if(tokens.empty()){error="Tokenization produced 0 tokens";return OperationStatus::ErrorInternal;}std::unique_ptr<LlamaSamplerPipeline> sampler;try{sampler=std::make_unique<LlamaSamplerPipeline>(req.resolved_sampler(),llama_model_get_vocab(model_->raw()),req.options.grammar_gbnf,req.options.grammar_root,banned_ids(tok,req.options.banned_tokens));}catch(const std::exception& e){error=e.what();return OperationStatus::ErrorInvalidConfig;}
 const bool reset=req.options.reset_session;const uint32_t anchor=req.options.anchor_turn;const bool persist=req.model_config.persistent_cache||(req.options.prepare_prefix_only&&!req.env_config.session_cache_path.empty());if(req.model_config.persistent_cache&&(!reset||!anchor)){error="persistent_cache requires reset_session=true and anchor_turn > 0";return OperationStatus::ErrorInvalidConfig;}size_t anchor_pos=0;if(reset&&anchor){if(!chat||chat->messages.empty()){error="anchor_turn requires ChatInput";return OperationStatus::ErrorInvalidConfig;}size_t anchor_msg=chat->messages.size();uint32_t turn=0;for(size_t i=0;i<chat->messages.size();++i)if(chat->messages[i].role=="user"&&++turn==anchor){anchor_msg=i;break;}if(anchor_msg==chat->messages.size()){error="anchor_turn exceeds user turns";return OperationStatus::ErrorInvalidConfig;}if(!session.kv_tokens.empty()||persist||req.options.prepare_prefix_only){std::vector<ChatMessage> prefix(chat->messages.begin(),chat->messages.begin()+static_cast<std::ptrdiff_t>(anchor_msg));auto prefix_tokens=tok.tokenize(apply_chat_template(*model_,req.model_config.llm_params(),*chat,prefix,false),false,true);while(anchor_pos<prefix_tokens.size()&&anchor_pos<tokens.size()&&prefix_tokens[anchor_pos]==tokens[anchor_pos])++anchor_pos;}}
 if(req.options.prepare_prefix_only) {
  tokens.resize(anchor_pos);
 }
 const std::string canonical_model=utils::canonical_model_key(model_->path());size_t persistent_reused=0;bool cache_hit=false;std::error_code ec;const auto file_size=std::filesystem::file_size(model_->path(),ec);auto metadata=[&]{PersistentCacheMetadata m;m.session_id=req.session_id;m.model_path=canonical_model;m.model_size=ec?0:file_size;m.model_mtime=utils::file_mtime(model_->path());m.system_prompt=req.model_config.llm_params().system_prompt;m.chat_template=req.model_config.llm_params().chat_template;m.thinking_mode=req.model_config.llm_params().thinking_mode;m.reasoning_format=req.model_config.llm_params().reasoning_format;m.context_size=ctx_cfg_.n_ctx;m.type_k=ctx_cfg_.type_k;m.type_v=ctx_cfg_.type_v;m.flash_attn=ctx_cfg_.flash_attn;m.anchor_turn=anchor;return m;};const auto cache_start=Clock::now();if(persist){std::vector<int32_t> prefix(tokens.begin(),tokens.begin()+static_cast<std::ptrdiff_t>(anchor_pos));PersistentCacheEntry entry;const auto path=utils::make_session_cache_file(req.env_config.session_cache_path,canonical_model,req.session_id);if(PromptCache::load(path,metadata(),prefix,entry)){session.context->clear_kv();if(session.context->restore_state(entry.state)){persistent_reused=entry.tokens.size();session.kv_tokens=std::move(entry.tokens);cache_hit=true;}else{session.context->clear_kv();session.kv_tokens.clear();}}}const double cache_ms=persist?std::chrono::duration<double,std::milli>(Clock::now()-cache_start).count():0;
 size_t reused=0;int32_t decode_pos=0;std::vector<int32_t> decode;if(reset&&!anchor){session.context->clear_kv();session.kv_tokens.clear();decode=tokens;}else{if(reset&&anchor&&!session.kv_tokens.empty()){const size_t n=std::min(anchor_pos,session.kv_tokens.size());if(!std::equal(session.kv_tokens.begin(),session.kv_tokens.begin()+static_cast<std::ptrdiff_t>(n),tokens.begin())){session.context->clear_kv();session.kv_tokens.clear();}else if(session.kv_tokens.size()>anchor_pos){if(session.context->remove_seq_kv(0,static_cast<int32_t>(anchor_pos),-1))session.kv_tokens.resize(anchor_pos);else{session.context->clear_kv();session.kv_tokens.clear();}}}if(!session.kv_tokens.empty()){size_t common=0;while(common<std::min(session.kv_tokens.size(),tokens.size())&&session.kv_tokens[common]==tokens[common])++common;if(common==session.kv_tokens.size()){if(!req.options.prepare_prefix_only&&tokens.size()==session.kv_tokens.size()&&!tokens.empty()){const size_t trim=session.kv_tokens.size()-1;if(session.context->remove_seq_kv(0,static_cast<int32_t>(trim),-1))session.kv_tokens.resize(trim);else{session.context->clear_kv();session.kv_tokens.clear();}}reused=session.kv_tokens.size();decode_pos=static_cast<int32_t>(session.kv_tokens.size());decode.assign(tokens.begin()+static_cast<std::ptrdiff_t>(session.kv_tokens.size()),tokens.end());}else if(chat||anchor){size_t keep=common;if(keep==tokens.size()&&keep)--keep;if(keep&&session.context->remove_seq_kv(0,static_cast<int32_t>(keep),-1))session.kv_tokens.resize(keep);else{session.context->clear_kv();session.kv_tokens.clear();}reused=session.kv_tokens.size();decode_pos=static_cast<int32_t>(session.kv_tokens.size());decode.assign(tokens.begin()+static_cast<std::ptrdiff_t>(session.kv_tokens.size()),tokens.end());}else{reused=session.kv_tokens.size();decode_pos=static_cast<int32_t>(session.kv_tokens.size());decode=tokens;}}else decode=tokens;}
 if(session.kv_tokens.size()+decode.size()>=session.context->n_ctx()){error="Prompt exceeds context n_ctx limit";return OperationStatus::ErrorTokenLimit;}prompt_ready(sink,req,tokens.size(),reused);if(req.is_aborted()||sink.is_aborted()){completed(sink,req,FinishReason::Cancelled);return OperationStatus::Success;}const auto prefill=Clock::now();if(!decode.empty()&&!session.context->decode_tokens(decode,decode_pos,req.request_abort,req.runtime_abort,req.batch_abort)){session.context->clear_kv();session.kv_tokens.clear();if(req.is_aborted()||sink.is_aborted()){completed(sink,req,FinishReason::Cancelled);return OperationStatus::Success;}error="Failed to decode prompt tokens";return OperationStatus::ErrorInternal;}const double prefill_ms=std::chrono::duration<double,std::milli>(Clock::now()-prefill).count();session.kv_tokens.insert(session.kv_tokens.end(),decode.begin(),decode.end());if(persist&&!cache_hit&&anchor_pos){std::vector<uint8_t> prefix_state;if(req.options.prepare_prefix_only){if(!session.context->save_state(prefix_state)){error="Failed to snapshot prefix state";return OperationStatus::ErrorInternal;}}else{std::vector<uint8_t> full_state;if(!session.context->save_state(full_state)){error="Failed to snapshot generation state";return OperationStatus::ErrorInternal;}const bool trimmed=session.context->remove_seq_kv(0,static_cast<int32_t>(anchor_pos),-1);const bool saved=trimmed&&session.context->save_state(prefix_state);const bool restored=session.context->restore_state(full_state);if(!trimmed||!saved||!restored){session.context->clear_kv();session.kv_tokens.clear();error="Failed to snapshot stable prefix";return OperationStatus::ErrorInternal;}}PersistentCacheEntry entry;entry.tokens.assign(tokens.begin(),tokens.begin()+static_cast<std::ptrdiff_t>(anchor_pos));entry.state=std::move(prefix_state);PromptCache::save(utils::make_session_cache_file(req.env_config.session_cache_path,canonical_model,req.session_id),metadata(),entry);}
 GenerateMetrics metrics;metrics.prompt_tokens=static_cast<int32_t>(tokens.size());metrics.prompt_time_ms=std::chrono::duration<double,std::milli>(Clock::now()-started).count();metrics.prefill_tps=prefill_ms>0?decode.size()*1000.0/prefill_ms:0;metrics.cache_hit=reused>0||persistent_reused>0;metrics.reused_tokens=reused?reused:persistent_reused;metrics.reuse_time_ms=cache_ms;metrics.reuse_tps=cache_ms>0?persistent_reused*1000.0/cache_ms:0;metrics.context_size=session.context->n_ctx();metrics.context_usage_percent=100.0*session.kv_tokens.size()/std::max(1u,session.context->n_ctx());GenerateEvent metric;metric.kind=EventKind::Metrics;metric.modality=Modality::Llm;metric.request_id=req.request_id;metric.batch_index=req.batch_index;metric.payload=metrics;sink.emit(metric);if(req.options.max_tokens==0){completed(sink,req,FinishReason::Length);return OperationStatus::Success;}sampler->accept_prompt(session.kv_tokens);
 bool thinking=starts_thinking(req,prompt);sink.set_in_thinking(thinking);std::string pending;int32_t pos=static_cast<int32_t>(session.kv_tokens.size());FinishReason reason=FinishReason::Length;for(int32_t i=0;i<req.options.max_tokens;++i){if(req.is_aborted()||sink.is_aborted()){reason=FinishReason::Cancelled;break;}if(session.kv_tokens.size()>=session.context->n_ctx()){reason=FinishReason::ContextLimit;break;}const int32_t token=sampler->sample(session.context->raw_ctx());if(token<0){error="Sampler failed";return OperationStatus::ErrorInternal;}if(tok.is_eog(token)){reason=FinishReason::EOG;break;}if(!emit_piece(sink,req,thinking,pending,tok.token_to_piece(token),token)){if(req.is_aborted()||sink.is_aborted())reason=FinishReason::Cancelled;break;}if(!session.context->decode_tokens({token},pos,req.request_abort,req.runtime_abort,req.batch_abort)){if(req.is_aborted()||sink.is_aborted()){reason=FinishReason::Cancelled;break;}session.context->clear_kv();session.kv_tokens.clear();error="Failed to decode generated token";return OperationStatus::ErrorInternal;}session.kv_tokens.push_back(token);++pos;}flush_thinking(sink,req,thinking,pending);completed(sink,req,reason);return OperationStatus::Success;
 }catch(const std::exception& e){error=std::string("Generate failed: ")+e.what();return OperationStatus::ErrorInternal;}}
OperationStatus LlamaLlmInstance::execute_batch(const std::vector<PreparedSlot>& slots, bool fail_fast,
    std::vector<OperationStatus>& statuses, std::vector<std::string>& errors) {
    statuses.assign(slots.size(), OperationStatus::Success);
    errors.assign(slots.size(), {});
    if (slots.empty()) return OperationStatus::Success;
    if (!model_ || !model_->raw()) return OperationStatus::ErrorNotReady;
    const uint32_t requested = std::max<uint32_t>(ctx_cfg_.n_seq_max, static_cast<uint32_t>(slots.size()));
    if (!batch_ctx_ || !batch_ctx_->valid() || batch_ctx_->n_seq_max() < requested) {
        auto cfg = ctx_cfg_; cfg.n_seq_max = requested;
        batch_ctx_ = std::make_unique<LlamaContext>(model_, cfg);
        if (!batch_ctx_->valid()) { batch_ctx_.reset(); return OperationStatus::ErrorContextCreateFailed; }
    }
    batch_ctx_->clear_kv();
    LlamaBatchConfig cfg;
    cfg.n_batch = batch_ctx_->n_batch(); cfg.n_seq_max = batch_ctx_->n_seq_max();
    cfg.n_ctx = batch_ctx_->n_ctx(); cfg.n_ctx_seq = batch_ctx_->n_ctx_seq();
    cfg.kv_unified = batch_ctx_->kv_unified();
    LlamaBatchScheduler scheduler(cfg);
    struct Runtime {
        std::unique_ptr<LlamaSamplerPipeline> sampler;
        bool thinking = false;
        bool metrics_emitted = false;
        Clock::time_point started = Clock::now();
        size_t prompt_tokens = 0;
    };
    std::vector<Runtime> runtime(slots.size());
    bool failed = false;
    auto set_error = [&](size_t i, OperationStatus status, std::string message) {
        statuses[i] = status; errors[i] = std::move(message); failed = true;
    };
    LlamaTokenizer tok(model_);
    const auto* vocab = llama_model_get_vocab(model_->raw());
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& req = slots[i].request; auto* sink = slots[i].sink;
        if (!sink) { set_error(i, OperationStatus::ErrorInternal, "Missing event sink"); continue; }
        if (req.is_aborted() || sink->is_aborted()) { completed(*sink, req, FinishReason::Cancelled); continue; }
        if (fail_fast && failed) { completed(*sink, req, FinishReason::Cancelled); continue; }
        try {
            runtime[i].started = Clock::now();
            std::string prompt;
            const auto* chat = std::get_if<ChatInput>(&req.input);
            if (chat) prompt = apply_chat_template(*model_, req.model_config.llm_params(), *chat, chat->messages, true);
            else if (const auto* text = std::get_if<TextInput>(&req.input)) prompt = text->render();
            else { set_error(i, OperationStatus::ErrorInvalidInput, "llama_cpp LLM requires TextInput or ChatInput"); continue; }
            auto tokens = tok.tokenize(prompt, chat == nullptr, true);
            const size_t prompt_count = tokens.size();
            runtime[i].prompt_tokens = prompt_count;
            runtime[i].sampler = std::make_unique<LlamaSamplerPipeline>(req.resolved_sampler(), vocab,
                req.options.grammar_gbnf, req.options.grammar_root, banned_ids(tok, req.options.banned_tokens));
            std::string enqueue_error;
            const auto status = scheduler.enqueue(i, std::move(tokens), req.options.max_tokens, enqueue_error);
            if (status != OperationStatus::Success) { set_error(i, status, std::move(enqueue_error)); continue; }
            runtime[i].thinking = starts_thinking(req, prompt);
            prompt_ready(*sink, req, prompt_count, 0);
        } catch (const std::exception& e) { set_error(i, OperationStatus::ErrorInvalidConfig, e.what()); }
    }
    std::vector<size_t> cancelled;
    std::vector<BatchTokenItem> batch;
    std::vector<ReleasedSlot> limited;
    std::vector<int32_t> freed;
    while (scheduler.has_work()) {
        scheduler.admit(fail_fast && failed, cancelled);
        for (size_t i : cancelled) if (slots[i].sink) completed(*slots[i].sink, slots[i].request, FinishReason::Cancelled);
        if (!scheduler.has_work()) break;
        scheduler.build_step(batch, limited);
        for (const auto& item : limited) {
            batch_ctx_->remove_seq_kv(item.seq_id, -1, -1);
            completed(*slots[item.slot_index].sink, slots[item.slot_index].request, item.reason);
        }
        if (batch.empty()) {
            if (!limited.empty()) continue;
            for (const auto& item : scheduler.active_slots())
                set_error(item.slot_index, OperationStatus::ErrorTokenLimit,
                          "No batch capacity for scheduled prompt");
            scheduler.abort_all_active(freed);
            for (int32_t seq : freed) batch_ctx_->remove_seq_kv(seq, -1, -1);
            break;
        }
        if (!batch_ctx_->decode_multi_seq(batch)) {
            for (const auto& item : scheduler.active_slots())
                set_error(item.slot_index, OperationStatus::ErrorInternal, "llama_decode multi-sequence failed");
            scheduler.abort_all_active(freed);
            for (int32_t seq : freed) batch_ctx_->remove_seq_kv(seq, -1, -1);
            scheduler.admit(true, cancelled);
            for (size_t i : cancelled) if (slots[i].sink) completed(*slots[i].sink, slots[i].request, FinishReason::Cancelled);
            break;
        }
        auto& active = scheduler.active_slots();
        std::vector<bool> remove(active.size(), false);
        for (size_t k = 0; k < active.size(); ++k) {
            auto& item = active[k]; const size_t i = item.slot_index;
            const auto& req = slots[i].request; auto* sink = slots[i].sink;
            if (req.is_aborted() || sink->is_aborted() || (fail_fast && failed)) {
                completed(*sink, req, FinishReason::Cancelled); remove[k] = true; continue;
            }
            if (item.just_finished_prefill) {
                runtime[i].sampler->accept_prompt(item.prompt_tokens);
                if (runtime[i].thinking) sink->set_in_thinking(true);
                runtime[i].metrics_emitted = true;
                const double elapsed_ms = std::chrono::duration<double, std::milli>(
                    Clock::now() - runtime[i].started).count();
                GenerateMetrics metrics;
                metrics.prompt_tokens = static_cast<int32_t>(runtime[i].prompt_tokens);
                metrics.prompt_time_ms = elapsed_ms;
                metrics.prefill_tps = elapsed_ms > 0.0
                    ? static_cast<double>(runtime[i].prompt_tokens) * 1000.0 / elapsed_ms : 0.0;
                metrics.context_size = batch_ctx_->n_ctx();
                metrics.context_usage_percent = 100.0 * static_cast<double>(item.kv_tokens_used) /
                    std::max(1u, batch_ctx_->n_ctx());
                GenerateEvent metric;
                metric.kind = EventKind::Metrics; metric.modality = Modality::Llm;
                metric.request_id = req.request_id; metric.batch_index = req.batch_index;
                metric.payload = metrics;
                sink->emit(metric);
            }
            if (item.batch_logit_idx < 0) continue;
            if (req.options.max_tokens == 0) { completed(*sink, req, FinishReason::Length); remove[k] = true; continue; }
            const int32_t token = runtime[i].sampler->sample(batch_ctx_->raw_ctx(), item.batch_logit_idx);
            if (token < 0) { set_error(i, OperationStatus::ErrorInternal, "Sampler failed"); remove[k] = true; continue; }
            if (tok.is_eog(token)) { completed(*sink, req, FinishReason::EOG); remove[k] = true; continue; }
            ++item.generated_count;
            GenerateEvent ev; ev.kind = EventKind::TextDelta; ev.modality = Modality::Llm;
            ev.request_id = req.request_id; ev.batch_index = req.batch_index;
            ev.payload = TextDeltaData{tok.token_to_piece(token), token};
            if (!sink->emit(ev)) { if (req.is_aborted() || sink->is_aborted()) completed(*sink, req, FinishReason::Cancelled); remove[k] = true; continue; }
            if (item.generated_count >= item.max_tokens) { completed(*sink, req, FinishReason::Length); remove[k] = true; continue; }
            item.pending_token = token;
        }
        scheduler.release_marked(remove, freed);
        for (int32_t seq : freed) batch_ctx_->remove_seq_kv(seq, -1, -1);
    }
    scheduler.admit(true, cancelled);
    for (size_t i : cancelled) if (slots[i].sink) completed(*slots[i].sink, slots[i].request, FinishReason::Cancelled);
    batch_ctx_->clear_kv();
    return OperationStatus::Success;
}
} // namespace simulacrum::machina
