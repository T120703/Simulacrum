#include "agent/pipeline/nexus_bridge.hpp"

#include <algorithm>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <exception>
#include <future>
#include <sstream>
#include <thread>
#include <utility>

namespace simulacrum::agent {
namespace {

std::string trim_ws(const std::string& text) {
    size_t first = 0;
    while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
    size_t last = text.size();
    while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) --last;
    return text.substr(first, last - first);
}

nexus::Json parse_tool_args_json(const std::string& raw) {
    const std::string trimmed = trim_ws(raw);
    if (trimmed.empty()) return nexus::Json::object();
    try {
        nexus::Json parsed = nexus::Json::parse(trimmed);
        return parsed.is_object() ? parsed : nexus::Json{{"input", std::move(parsed)}};
    } catch (...) {
        return nexus::Json{{"input", trimmed}};
    }
}

cognitive::ToolResult format_tool_result(const nexus::Result<nexus::Json>& result) {
    if (!result.ok()) return {false, {}, result.error_message, false};
    const auto& value = result.value;
    if (value.is_object() && value.contains("content") && value["content"].is_array()) {
        std::ostringstream output;
        bool first = true;
        for (const auto& item : value["content"]) {
            if (!item.is_object() || !item.contains("text") || !item["text"].is_string()) continue;
            if (!first) output << '\n';
            output << item["text"].get<std::string>();
            first = false;
        }
        const std::string text = first ? value.dump() : output.str();
        if (value.value("isError", false)) return {false, {}, text, false};
        return {true, text, {}, false};
    }
    if (value.is_string()) return {true, value.get<std::string>(), {}, false};
    return {true, value.dump(), {}, false};
}

} // namespace

NexusToolBridge::NexusToolBridge(nexus::NexusHub* hub,
                                 cognitive::ToolRegistry* registry,
                                 LogFn log_fn)
    : hub_(hub), registry_(registry), log_fn_(std::move(log_fn)) {}

NexusToolBridge::~NexusToolBridge() {
    detach_all();
}

cognitive::ToolRiskTier NexusToolBridge::map_risk_tier(nexus::RiskTier tier) noexcept {
    switch (tier) {
        case nexus::RiskTier::ReadOnly:       return cognitive::ToolRiskTier::ReadOnly;
        case nexus::RiskTier::WorkspaceWrite: return cognitive::ToolRiskTier::WorkspaceWrite;
        case nexus::RiskTier::SideEffectExec: return cognitive::ToolRiskTier::SideEffectExec;
        case nexus::RiskTier::Privileged:     return cognitive::ToolRiskTier::Privileged;
    }
    return cognitive::ToolRiskTier::Privileged;
}

std::string NexusToolBridge::make_qualified_tool_name(const std::string& endpoint_id,
                                                      const std::string& tool_name) {
    return "nexus." + endpoint_id + "." + tool_name;
}

void NexusToolBridge::on_endpoint_lifecycle(const nexus::EndpointCapabilities& caps, bool attached) {
    if (!registry_ || caps.endpoint_id.empty()) return;

    std::vector<std::string> removed;
    std::vector<std::string> added;
    std::vector<std::string> messages;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto previous = owned_by_endpoint_.find(caps.endpoint_id);
        if (previous != owned_by_endpoint_.end()) {
            removed = std::move(previous->second);
            owned_by_endpoint_.erase(previous);
        }
        for (const auto& name : removed) (void)registry_->unregister_tool(name);

        if (attached && hub_) {
            for (const auto& descriptor : caps.tools) {
                if (descriptor.name.empty()) continue;
                const std::string qualified = make_qualified_tool_name(caps.endpoint_id, descriptor.name);
                const std::string endpoint_id = caps.endpoint_id;
                const std::string original_name = descriptor.name;
                nexus::NexusHub* const hub = hub_;

                cognitive::ToolSpec spec;
                spec.name = qualified;
                spec.description = descriptor.description.empty()
                    ? "Nexus tool " + original_name + " (" + endpoint_id + ")"
                    : descriptor.description;
                spec.args_hint = descriptor.input_schema.dump();
                spec.risk_tier = map_risk_tier(descriptor.risk_tier);
                spec.max_output_chars = 2000;
                spec.handler = [hub, endpoint_id, original_name](const std::string& raw,
                                                                  const std::string&) {
                    return format_tool_result(hub->call_tool(endpoint_id, original_name,
                                                              parse_tool_args_json(raw)));
                };

                if (registry_->register_tool_if_absent(std::move(spec))) {
                    added.push_back(qualified);
                } else {
                    messages.push_back("NexusToolBridge: name collision; kept existing tool '" + qualified + "'");
                }
            }
            if (!added.empty()) owned_by_endpoint_.emplace(caps.endpoint_id, added);
        }
    }

    if (log_fn_) {
        for (const auto& message : messages) log_fn_(message);
        if (!added.empty())
            log_fn_("NexusToolBridge: registered " + std::to_string(added.size()) +
                    " tools for '" + caps.endpoint_id + "'");
        if (!attached && !removed.empty())
            log_fn_("NexusToolBridge: removed " + std::to_string(removed.size()) +
                    " tools for '" + caps.endpoint_id + "'");
    }
}

void NexusToolBridge::detach_all() {
    if (!registry_) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [endpoint_id, names] : owned_by_endpoint_) {
        (void)endpoint_id;
        for (const auto& name : names) (void)registry_->unregister_tool(name);
    }
    owned_by_endpoint_.clear();
}

std::vector<std::string> NexusToolBridge::registered_tools_for(const std::string& endpoint_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = owned_by_endpoint_.find(endpoint_id);
    return found == owned_by_endpoint_.end() ? std::vector<std::string>{} : found->second;
}

struct NexusTurnDispatcher::Impl {
    enum class JobKind : uint8_t { SyncTurn, AsyncEnvelopeTurn, IdleTask };

    struct Job {
        JobKind kind = JobKind::SyncTurn;
        std::string user_input;
        std::string session_id;
        std::string source_endpoint;
        std::string correlation_id;
        std::string request_id;
        ui::GenerationCallbacks callbacks;
        ui::InferenceStats* sync_stats = nullptr;
        std::shared_ptr<std::promise<std::string>> promise;
        std::shared_ptr<std::atomic<bool>> abort_signal;
        std::shared_ptr<std::atomic<bool>> hub_cancellable;
        IdleTaskFn idle_task;
    };

    Impl(nexus::NexusHub* hub_arg, TurnExecutorFn executor_arg, size_t queue_limit)
        : hub(hub_arg), executor(std::move(executor_arg)), max_queue_depth(std::max<size_t>(1, queue_limit)) {}

    std::string make_correlation_id() {
        return "agent-turn-" + std::to_string(next_id.fetch_add(1, std::memory_order_relaxed));
    }

    void send_busy_response(const nexus::IoEnvelope& input) {
        if (!hub || input.kind != nexus::MessageKind::Request || input.id.empty() ||
            input.source_endpoint.empty()) return;
        nexus::IoEnvelope response;
        response.id = input.id;
        response.correlation_id = input.correlation_id.empty() ? input.id : input.correlation_id;
        response.session_id = input.session_id;
        response.source_endpoint = "host.agent";
        response.target_endpoint = input.source_endpoint;
        response.kind = nexus::MessageKind::Response;
        response.modality = nexus::Modality::Json;
        response.error = nexus::IoError{-32004, "busy: turn queue full", nexus::Json::object()};
        (void)hub->publish(std::move(response));
    }

    void complete_sync(Job& job, std::string result, std::exception_ptr error = {}) {
        if (!job.promise) return;
        try {
            if (error) job.promise->set_exception(error);
            else job.promise->set_value(std::move(result));
        } catch (...) {}
    }

    void worker_loop() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [this] { return stop_requested || !queue.empty(); });
                if (stop_requested && queue.empty()) break;
                job = std::move(queue.front());
                queue.pop_front();
                active_correlation_id = job.correlation_id;
                active_abort_signal = job.abort_signal;
            }

            struct Cleanup {
                Impl* self;
                Job* job;
                ~Cleanup() {
                    {
                        std::lock_guard<std::mutex> lock(self->mutex);
                        self->active_correlation_id.clear();
                        self->active_abort_signal.reset();
                    }
                    if (self->hub && job->hub_cancellable && !job->correlation_id.empty())
                        self->hub->unregister_cancellable(job->correlation_id);
                }
            } cleanup{this, &job};

            if (job.kind == JobKind::IdleTask) {
                if (job.idle_task && !stop_requested) {
                    try { job.idle_task(); } catch (...) {}
                }
                continue;
            }
            if (job.abort_signal && job.abort_signal->load(std::memory_order_acquire)) {
                complete_sync(job, {});
                continue;
            }

            if (job.kind == JobKind::SyncTurn) {
                auto callbacks = job.callbacks;
                callbacks.abort_signal = job.abort_signal;
                try {
                    complete_sync(job, executor(job.user_input, *job.sync_stats, callbacks));
                } catch (...) {
                    complete_sync(job, {}, std::current_exception());
                }
                continue;
            }

            ui::InferenceStats stats{};
            ui::GenerationCallbacks callbacks;
            callbacks.abort_signal = job.abort_signal;
            callbacks.on_token = [this, &job](const std::string& piece) {
                if (!hub || piece.empty()) return;
                nexus::IoEnvelope event;
                event.correlation_id = job.correlation_id;
                event.session_id = job.session_id;
                event.source_endpoint = "host.agent";
                event.target_endpoint = job.source_endpoint;
                event.kind = nexus::MessageKind::StreamChunk;
                event.modality = nexus::Modality::Text;
                event.method = nexus::methods::kChatToken;
                event.payload = piece;
                (void)hub->publish(std::move(event));
            };
            callbacks.on_reasoning = [this, &job](const std::string& piece) {
                if (!hub || piece.empty()) return;
                nexus::IoEnvelope event;
                event.correlation_id = job.correlation_id;
                event.session_id = job.session_id;
                event.source_endpoint = "host.agent";
                event.target_endpoint = job.source_endpoint;
                event.kind = nexus::MessageKind::StreamChunk;
                event.modality = nexus::Modality::Text;
                event.method = nexus::methods::kChatReasoning;
                event.payload = piece;
                (void)hub->publish(std::move(event));
            };

            std::string reply;
            std::string error;
            try {
                reply = executor(job.user_input, stats, callbacks);
            } catch (const std::exception& exception) {
                error = exception.what();
            } catch (...) {
                error = "unknown error during turn execution";
            }
            const bool cancelled = job.abort_signal && job.abort_signal->load(std::memory_order_acquire);

            if (hub) {
                if (!job.request_id.empty() && !job.source_endpoint.empty()) {
                    nexus::IoEnvelope response;
                    response.id = job.request_id;
                    response.correlation_id = job.correlation_id;
                    response.session_id = job.session_id;
                    response.source_endpoint = "host.agent";
                    response.target_endpoint = job.source_endpoint;
                    response.kind = nexus::MessageKind::Response;
                    response.modality = nexus::Modality::Json;
                    if (!error.empty()) {
                        response.error = nexus::IoError{-32000, error, nexus::Json::object()};
                    } else {
                        response.payload = nexus::Json{
                            {"text", reply}, {"cancelled", cancelled},
                            {"prompt_tokens", stats.prompt_tokens}, {"gen_tokens", stats.gen_tokens},
                            {"total_time_ms", stats.total_time_ms}
                        };
                    }
                    (void)hub->publish(std::move(response));
                }
                nexus::IoEnvelope end;
                end.correlation_id = job.correlation_id;
                end.session_id = job.session_id;
                end.source_endpoint = "host.agent";
                end.target_endpoint = job.source_endpoint;
                end.kind = nexus::MessageKind::StreamEnd;
                end.modality = nexus::Modality::Json;
                end.method = nexus::methods::kChatDone;
                end.payload = nexus::Json{{"text", reply}, {"cancelled", cancelled}, {"error", error}};
                (void)hub->publish(std::move(end));
            }
        }
        running.store(false, std::memory_order_release);
    }

    nexus::NexusHub* hub = nullptr;
    TurnExecutorFn executor;
    const size_t max_queue_depth;
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> queue;
    std::string active_correlation_id;
    std::shared_ptr<std::atomic<bool>> active_abort_signal;
    bool stop_requested = false;
    std::atomic<bool> running{false};
    std::atomic<uint64_t> next_id{1};
    nexus::SubscriptionId cancel_subscription = 0;
    std::thread worker;
};

NexusTurnDispatcher::NexusTurnDispatcher(nexus::NexusHub* hub,
                                         TurnExecutorFn executor,
                                         size_t max_queue_depth)
    : impl_(std::make_unique<Impl>(hub, std::move(executor), max_queue_depth)) {}

NexusTurnDispatcher::~NexusTurnDispatcher() {
    stop();
}

void NexusTurnDispatcher::start() {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->running.load(std::memory_order_acquire)) return;
        impl_->stop_requested = false;
        impl_->running.store(true, std::memory_order_release);
    }
    if (impl_->hub && impl_->cancel_subscription == 0) {
        impl_->cancel_subscription = impl_->hub->subscribe(
            nexus::methods::kControlCancel,
            [this](const nexus::IoEnvelope& envelope) {
                std::string correlation = envelope.correlation_id;
                if (correlation.empty()) {
                    if (const auto* payload = std::get_if<nexus::Json>(&envelope.payload);
                        payload && payload->is_object())
                        correlation = payload->value("correlation_id", std::string{});
                }
                cancel_correlation(correlation);
            });
    }
    impl_->worker = std::thread([this] { impl_->worker_loop(); });
}

void NexusTurnDispatcher::stop() {
    std::deque<Impl::Job> cancelled;
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->running.load(std::memory_order_acquire) && !impl_->worker.joinable()) return;
        impl_->stop_requested = true;
        if (impl_->active_abort_signal)
            impl_->active_abort_signal->store(true, std::memory_order_release);
        cancelled.swap(impl_->queue);
        if (impl_->worker.joinable() && impl_->worker.get_id() != std::this_thread::get_id())
            worker = std::move(impl_->worker);
    }
    impl_->cv.notify_all();
    if (impl_->hub && impl_->cancel_subscription != 0) {
        impl_->hub->unsubscribe(impl_->cancel_subscription);
        impl_->cancel_subscription = 0;
    }
    for (auto& job : cancelled) {
        if (job.abort_signal) job.abort_signal->store(true, std::memory_order_release);
        if (impl_->hub && job.hub_cancellable && !job.correlation_id.empty())
            impl_->hub->unregister_cancellable(job.correlation_id);
        impl_->complete_sync(job, {});
    }
    if (worker.joinable()) worker.join();
    impl_->running.store(false, std::memory_order_release);
}

bool NexusTurnDispatcher::is_running() const noexcept {
    return impl_->running.load(std::memory_order_acquire);
}

void NexusTurnDispatcher::cancel_correlation(const std::string& correlation_id) {
    if (correlation_id.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->active_correlation_id == correlation_id && impl_->active_abort_signal)
        impl_->active_abort_signal->store(true, std::memory_order_release);
    for (auto& job : impl_->queue) {
        if (job.correlation_id == correlation_id && job.abort_signal)
            job.abort_signal->store(true, std::memory_order_release);
    }
}

std::string NexusTurnDispatcher::submit_sync(const std::string& user_input,
                                             ui::InferenceStats& out_stats,
                                             const ui::GenerationCallbacks& callbacks,
                                             const std::string& session_id,
                                             const std::string& source_endpoint,
                                             const std::string& correlation_id) {
    if (!impl_->executor) throw std::runtime_error("NexusTurnDispatcher executor belum dipasang.");
    if (!is_running()) throw std::runtime_error("NexusTurnDispatcher belum berjalan.");

    const std::string correlation = correlation_id.empty() ? impl_->make_correlation_id() : correlation_id;
    auto promise = std::make_shared<std::promise<std::string>>();
    auto future = promise->get_future();
    auto hub_cancel = impl_->hub ? impl_->hub->register_cancellable(correlation) : nullptr;
    auto abort = callbacks.abort_signal ? callbacks.abort_signal : hub_cancel;
    if (!abort) abort = std::make_shared<std::atomic<bool>>(false);

    Impl::Job job;
    job.kind = Impl::JobKind::SyncTurn;
    job.user_input = user_input;
    job.session_id = session_id;
    job.source_endpoint = source_endpoint;
    job.correlation_id = correlation;
    job.callbacks = callbacks;
    job.sync_stats = &out_stats;
    job.promise = promise;
    job.abort_signal = std::move(abort);
    job.hub_cancellable = std::move(hub_cancel);

    bool full = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->stop_requested) full = true;
        else if (impl_->queue.size() >= impl_->max_queue_depth) full = true;
        else impl_->queue.push_back(std::move(job));
    }
    if (full) {
        if (impl_->hub && job.hub_cancellable)
            impl_->hub->unregister_cancellable(correlation);
        throw std::runtime_error("Antrean giliran sedang penuh atau dispatcher berhenti (busy).");
    }
    impl_->cv.notify_one();
    return future.get();
}

nexus::Result<void> NexusTurnDispatcher::enqueue_envelope(const nexus::IoEnvelope& envelope) {
    if (!is_running() || !impl_->executor)
        return nexus::Result<void>::failure(nexus::NexusStatus::NotConnected, "dispatcher not running");

    std::string input;
    if (const auto* text = std::get_if<std::string>(&envelope.payload)) {
        input = *text;
    } else if (const auto* payload = std::get_if<nexus::Json>(&envelope.payload);
               payload && payload->is_object()) {
        input = payload->value("text", payload->value("input", std::string{}));
    }
    if (input.empty())
        return nexus::Result<void>::failure(nexus::NexusStatus::InvalidMessage, "chat/input text is empty");

    const std::string correlation = !envelope.correlation_id.empty()
        ? envelope.correlation_id
        : (!envelope.id.empty() ? envelope.id : impl_->make_correlation_id());
    auto hub_cancel = impl_->hub ? impl_->hub->register_cancellable(correlation) : nullptr;
    auto abort = hub_cancel ? hub_cancel : std::make_shared<std::atomic<bool>>(false);

    Impl::Job job;
    job.kind = Impl::JobKind::AsyncEnvelopeTurn;
    job.user_input = std::move(input);
    job.session_id = envelope.session_id;
    job.source_endpoint = envelope.source_endpoint;
    job.correlation_id = correlation;
    job.request_id = envelope.kind == nexus::MessageKind::Request ? envelope.id : std::string{};
    job.abort_signal = std::move(abort);
    job.hub_cancellable = std::move(hub_cancel);

    bool full = false;
    bool stopping = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        stopping = impl_->stop_requested;
        if (stopping) {
            // Leave the queue untouched; release the cancellable after unlocking.
        } else if (impl_->queue.size() >= impl_->max_queue_depth) {
            full = true;
        } else {
            impl_->queue.push_back(std::move(job));
        }
    }
    if (stopping || full) {
        if (impl_->hub && job.hub_cancellable)
            impl_->hub->unregister_cancellable(correlation);
        if (full) impl_->send_busy_response(envelope);
        return nexus::Result<void>::failure(
            stopping ? nexus::NexusStatus::Closed : nexus::NexusStatus::Busy,
            stopping ? "dispatcher stopping" : "turn queue full");
    }
    impl_->cv.notify_one();
    return nexus::Result<void>::success();
}

bool NexusTurnDispatcher::try_enqueue_idle_task(IdleTaskFn task) {
    if (!task || !is_running()) return false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->stop_requested || !impl_->queue.empty() || !impl_->active_correlation_id.empty())
            return false;
        Impl::Job job;
        job.kind = Impl::JobKind::IdleTask;
        job.idle_task = std::move(task);
        impl_->queue.push_back(std::move(job));
    }
    impl_->cv.notify_one();
    return true;
}

size_t NexusTurnDispatcher::pending_count() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->queue.size();
}

} // namespace simulacrum::agent
