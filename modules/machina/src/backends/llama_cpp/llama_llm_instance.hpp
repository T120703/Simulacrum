#pragma once

#include "backends/llama_cpp/llama_context.hpp"
#include "backends/llama_cpp/llama_model_store.hpp"
#include "primitive/driver_spi.hpp"

#include <chrono>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::machina {

class LlamaLlmInstance final : public IModelInstance {
public:
    LlamaLlmInstance(std::shared_ptr<LlamaModel> model, LlamaContextConfig ctx_cfg);
    ~LlamaLlmInstance() override = default;
    Modality modality() const override { return Modality::Llm; }
    std::string backend_name() const override { return "llama_cpp"; }
    ModelCapabilities capabilities() const override;
    std::string model_id() const override;
    uint32_t context_size() const override { return ctx_cfg_.n_ctx; }
    OperationStatus execute(const PreparedRequest& req, IEventSink& sink,
                            std::string& err_out) override;
    OperationStatus execute_batch(const std::vector<PreparedSlot>& slots, bool fail_fast,
                                  std::vector<OperationStatus>& item_statuses,
                                  std::vector<std::string>& item_errors) override;
    void reset_session(const std::string& session_id) override;
    void reset_all_sessions() override;
private:
    struct SessionSlot {
        std::unique_ptr<LlamaContext> context;
        std::vector<int32_t> kv_tokens;
        std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();
    };
    Result<SessionSlot*> get_or_create_session(const std::string& session_id,
                                               const SessionConfig& session_cfg);
    void evict_expired(const SessionConfig& session_cfg);
    void evict_if_needed(const SessionConfig& session_cfg);
    void touch_order(const std::string& key, bool is_new, const SessionConfig& session_cfg);
    static std::string apply_chat_template(const LlamaModel& model, const LlmParams& llm,
                                           const ChatInput& chat,
                                           const std::vector<ChatMessage>& messages,
                                           bool add_assistant);
    std::shared_ptr<LlamaModel> model_;
    LlamaContextConfig ctx_cfg_;

    std::unordered_map<std::string, std::unique_ptr<SessionSlot>> sessions_;
    std::list<std::string> eviction_order_;
    std::unordered_map<std::string, std::list<std::string>::iterator> eviction_pos_;
    std::unique_ptr<LlamaContext> batch_ctx_;
};

} // namespace simulacrum::machina
