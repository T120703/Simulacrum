#pragma once

#include "machina/config.hpp"
#include "machina/event.hpp"
#include "machina/options.hpp"
#include "machina/request.hpp"
#include "machina/status.hpp"
#include "machina/types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace simulacrum::machina {

struct ModelCapabilities {
    bool kv_sessions = false;
    bool state_snapshot = false;
    bool multi_sequence = false;
    bool native_batch = false;
    bool grammar_gbnf = false;
    bool banned_tokens = false;
    bool streaming_output = false;
    std::vector<std::string> sampler_modes = {"standard", "greedy"};
};
struct PreparedRequest {
    uint64_t request_id = 0;
    size_t batch_index = 0;
    Modality modality = Modality::Auto;
    std::string session_id;
    ModelConfig model_config;
    MachinaConfig env_config;
    GenerateInput input;
    GenerateOptions options;
    bool start_in_thinking = false;
    const std::atomic<bool>* request_abort = nullptr;
    const std::atomic<bool>* runtime_abort = nullptr;
    const std::atomic<bool>* batch_abort = nullptr;
    bool is_aborted() const noexcept {
        return (request_abort && request_abort->load(std::memory_order_relaxed)) ||
               (runtime_abort && runtime_abort->load(std::memory_order_relaxed)) ||
               (batch_abort && batch_abort->load(std::memory_order_relaxed));
    }
    int32_t resolved_threads() const noexcept {
        if (model_config.threads > 0) return model_config.threads;
        const unsigned int hw = std::thread::hardware_concurrency();
        return hw > 0 ? static_cast<int32_t>(hw) : 4;
    }
    SamplerParams resolved_sampler() const {
        SamplerParams result = model_config.llm_params().sampler;
        if (options.temperature) result.temperature = *options.temperature;
        if (options.top_p) result.top_p = *options.top_p;
        if (options.top_k) result.top_k = *options.top_k;
        return result;
    }
};
class IEventSink {
public:
    virtual ~IEventSink() = default;
    virtual bool emit(const GenerateEvent& event) = 0;
    virtual bool is_aborted() const = 0;
    virtual void set_in_thinking(bool in_thinking) { (void)in_thinking; }
};
struct PreparedSlot { PreparedRequest request; IEventSink* sink = nullptr; };
class IModelInstance {
public:
    virtual ~IModelInstance() = default;
    virtual Modality modality() const = 0;
    virtual std::string backend_name() const = 0;
    virtual ModelCapabilities capabilities() const = 0;
    virtual std::string model_id() const { return {}; }
    virtual std::string model_version() const { return {}; }
    virtual int32_t embedding_dimension() const { return 0; }
    virtual EmbeddingPooling embedding_pooling() const { return EmbeddingPooling::Unspecified; }
    virtual uint32_t context_size() const { return 0; }
    virtual OperationStatus execute(const PreparedRequest& req, IEventSink& sink,
                                    std::string& err_out) = 0;
    virtual OperationStatus execute_batch(const std::vector<PreparedSlot>& slots, bool fail_fast,
        std::vector<OperationStatus>& item_statuses, std::vector<std::string>& item_errors) {
        (void)slots; (void)fail_fast; (void)item_statuses; (void)item_errors;
        return OperationStatus::ErrorUnsupportedFeature;
    }
    virtual void reset_session(const std::string& session_id) { (void)session_id; }
    virtual void reset_all_sessions() {}
};
class IBackendDriver {
public:
    virtual ~IBackendDriver() = default;
    virtual std::string name() const = 0;
    virtual bool supports(Modality modality) const = 0;
    virtual OperationStatus initialize(OptionView global_opts, bool verbose, std::string& err_out) = 0;
    virtual void update_options(OptionView global_opts, bool verbose) = 0;
    virtual void shutdown() = 0;
    virtual OperationStatus validate_model_options(Modality modality, OptionView model_opts,
                                                    std::string& err_out) const {
        (void)modality; (void)model_opts; (void)err_out;
        return OperationStatus::Success;
    }
    virtual Result<std::unique_ptr<IModelInstance>> load_model(
        const ModelConfig& cfg, OptionView backend_model_opts, const MachinaConfig& env_cfg) = 0;
};

} // namespace simulacrum::machina
