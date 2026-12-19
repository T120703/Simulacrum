#pragma once

#include "machina/config.hpp"
#include "machina/event.hpp"
#include "machina/request.hpp"
#include "machina/status.hpp"
#include "primitive/driver_spi.hpp"
#include "primitive/model_pool.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::machina {

class EventDispatcher {
public:
    EventDispatcher(EventCallback request_cb, EventCallback batch_cb,
                    std::vector<EventCallback> global_cbs)
        : request_cb_(std::move(request_cb)), batch_cb_(std::move(batch_cb)),
          global_cbs_(std::move(global_cbs)) {}
    void dispatch(const GenerateEvent& event) const noexcept;
private:
    EventCallback request_cb_;
    EventCallback batch_cb_;
    std::vector<EventCallback> global_cbs_;
};

class EventPipeline {
public:
    static Result<PreparedRequest> prepare(uint64_t request_id, size_t batch_index,
        const ModelConfig& model_cfg, const MachinaConfig& env_cfg, const GenerateRequest& req,
        const ModelCapabilities& caps, const std::atomic<bool>* runtime_abort = nullptr,
        const std::atomic<bool>* batch_abort = nullptr);
    static std::unique_ptr<IEventSink> make_sink(const PreparedRequest& prepared,
        ModelEntry& entry, EventDispatcher dispatcher, GenerateResult& out_result);
    static OperationStatus finalize_sink(IEventSink& sink, OperationStatus driver_status,
                                         const std::string& driver_error);
    static bool try_serve_cached_embedding(const PreparedRequest& prepared,
        ModelEntry& entry, EventDispatcher dispatcher, GenerateResult& out_result,
        OperationStatus& out_status, std::string& out_error);
    static Result<GenerateResult> execute_single(uint64_t request_id, size_t batch_index,
        ModelEntry& entry, const ModelConfig& model_cfg, const MachinaConfig& env_cfg,
        const GenerateRequest& req, EventDispatcher dispatcher,
        const std::atomic<bool>* runtime_abort = nullptr,
        const std::atomic<bool>* batch_abort = nullptr);
    static std::string embedding_preprocessing_fingerprint(const TextInput& input);
};

} // namespace simulacrum::machina
