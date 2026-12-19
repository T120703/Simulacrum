#include "nexus/runtime/nexus_hub.hpp"
#include "nexus/mcp/mcp_bridge.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <utility>

namespace simulacrum::nexus {
namespace fs = std::filesystem;

namespace {

bool is_activity_method(const std::string& method) {
    return method == methods::kChatInput || method == methods::kChatCommand ||
           method == methods::kAudioInput;
}

bool manifest_allows(const EndpointManifest& manifest, const std::string& method) {
    if (manifest.allowed_methods.empty()) return true;
    return std::any_of(manifest.allowed_methods.begin(), manifest.allowed_methods.end(),
        [&](const std::string& pattern) { return match_method_pattern(pattern, method); });
}

bool risk_exceeds(RiskTier risk, RiskTier maximum) {
    return static_cast<uint8_t>(risk) > static_cast<uint8_t>(maximum);
}

IoEnvelope error_response(const std::string& id, int32_t code, std::string message) {
    IoEnvelope response;
    response.id = id;
    response.kind = MessageKind::Response;
    response.modality = Modality::Json;
    response.error = IoError{code, std::move(message), Json::object()};
    return response;
}

std::string read_text_file(const fs::path& path, bool& ok) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        ok = false;
        return {};
    }
    std::ostringstream contents;
    contents << input.rdbuf();
    ok = input.good() || input.eof();
    return ok ? contents.str() : std::string{};
}

} // namespace

struct NexusHub::Impl {
    enum class EndpointKind : uint8_t { InProcess, NativeManifest, McpManifest };

    struct EndpointEntry {
        EndpointKind kind = EndpointKind::InProcess;
        EndpointCapabilities caps;
        ITransport::Ptr transport;
        std::shared_ptr<McpClientBridge> mcp_client;
        std::optional<EndpointManifest> manifest;
        std::string manifest_signature;
        int restart_count = 0;
        std::atomic<bool> detached{false};
        std::mutex timer_mutex;
        std::vector<TimerId> timers;
    };

    struct Route {
        SubscriptionId id = 0;
        std::string pattern;
        RouteHandler handler;
    };

    struct PendingRequest {
        std::mutex mutex;
        std::condition_variable cv;
        std::string endpoint_id;
        bool completed = false;
        NexusStatus failure = NexusStatus::Ok;
        std::string failure_message;
        IoEnvelope response;
    };

    struct PendingHandshake {
        uint64_t id = 0;
        ITransport::Ptr transport;
        TimerId timeout_timer = 0;
    };

    struct HandshakeResult {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        bool accepted = false;
        std::string error;
        std::string request_id;
        EndpointCapabilities caps;
    };

    struct ManifestRecord {
        EndpointManifest manifest;
        std::string signature;
        int restart_count = 0;
        bool restart_pending = false;
        bool restart_exhausted = false;
        TimerId restart_timer = 0;
    };

    explicit Impl(IClock::Ptr source_clock)
        : clock(source_clock ? std::move(source_clock) : std::make_shared<SystemClock>()),
          scheduler(clock) {}

    std::string next_request_id() {
        return "nexus-" + std::to_string(request_sequence.fetch_add(1, std::memory_order_relaxed));
    }

    void emit_lifecycle(const EndpointCapabilities& caps, bool attached) {
        EndpointLifecycleCb callback;
        {
            std::lock_guard<std::mutex> lock(hooks_mutex);
            callback = lifecycle_callback;
        }
        if (callback) callback(caps, attached);
    }

    void add_timer(const std::shared_ptr<EndpointEntry>& entry, TimerId timer) {
        if (timer == 0) return;
        std::lock_guard<std::mutex> lock(entry->timer_mutex);
        if (entry->detached.load(std::memory_order_acquire)) {
            (void)scheduler.cancel(timer);
            return;
        }
        entry->timers.push_back(timer);
    }

    void cancel_timers(const std::shared_ptr<EndpointEntry>& entry) {
        std::vector<TimerId> timers;
        {
            std::lock_guard<std::mutex> lock(entry->timer_mutex);
            timers.swap(entry->timers);
        }
        for (const auto timer : timers) (void)scheduler.cancel(timer);
    }

    void bind_clock(const std::shared_ptr<EndpointEntry>& entry) {
        const auto subscription = entry->caps.clock;
        const auto endpoint_id = entry->caps.endpoint_id;
        std::weak_ptr<EndpointEntry> weak_entry = entry;
        auto send_event = [this, weak_entry, endpoint_id](const ClockEvent& event) {
            const auto locked = weak_entry.lock();
            if (!locked || locked->detached.load(std::memory_order_acquire) ||
                !locked->transport || locked->transport->state() != TransportState::Connected) {
                return;
            }
            auto sent = locked->transport->send(make_clock_envelope(event, "nexus.clock", endpoint_id));
            if (sent) {
                clock_events_sent.fetch_add(1, std::memory_order_relaxed);
            } else if (sent.status == NexusStatus::BackpressureDropped) {
                messages_dropped.fetch_add(1, std::memory_order_relaxed);
            }
        };

        if (subscription.tick_interval_ms > 0) {
            add_timer(entry, scheduler.schedule_every(subscription.tick_interval_ms, send_event,
                {"endpoint:" + endpoint_id, "", true}));
        }
        const bool wants_idle = subscription.idle_threshold_ms > 0 &&
            (subscription.events.empty() ||
             std::find(subscription.events.begin(), subscription.events.end(), ClockEventKind::IdleReached) != subscription.events.end() ||
             std::find(subscription.events.begin(), subscription.events.end(), ClockEventKind::ActivityResumed) != subscription.events.end());
        if (wants_idle) {
            IdleWatchConfig idle;
            idle.tag = "endpoint:" + endpoint_id;
            idle.threshold_ms = subscription.idle_threshold_ms;
            add_timer(entry, scheduler.watch_idle(idle, send_event));
        }
        if (std::find(subscription.events.begin(), subscription.events.end(), ClockEventKind::DayPartChanged) != subscription.events.end()) {
            add_timer(entry, scheduler.watch_daypart_change(send_event, "endpoint:" + endpoint_id));
        }
    }

    void wake_pending(const std::string& endpoint_id, NexusStatus status, const std::string& message) {
        std::vector<std::shared_ptr<PendingRequest>> waiting;
        {
            std::lock_guard<std::mutex> lock(pending_mutex);
            for (auto it = pending_requests.begin(); it != pending_requests.end();) {
                if (endpoint_id.empty() || it->second->endpoint_id == endpoint_id) {
                    waiting.push_back(it->second);
                    it = pending_requests.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const auto& pending : waiting) {
            {
                std::lock_guard<std::mutex> lock(pending->mutex);
                pending->failure = status;
                pending->failure_message = message;
                pending->completed = true;
            }
            pending->cv.notify_all();
        }
    }

    void wire_native(const std::shared_ptr<EndpointEntry>& entry) {
        const auto endpoint_id = entry->caps.endpoint_id;
        std::weak_ptr<EndpointEntry> weak_entry = entry;
        entry->transport->set_receive_handler([this, weak_entry](IoEnvelope&& envelope) {
            if (const auto locked = weak_entry.lock()) handle_endpoint_message(locked, std::move(envelope));
        });
        entry->transport->set_state_handler([this, weak_entry](TransportState state, const std::string&) {
            if (state == TransportState::Closed || state == TransportState::Failed) {
                if (const auto locked = weak_entry.lock()) endpoint_disconnected(locked);
            }
        });
        (void)endpoint_id;
    }

    void send_error(const std::shared_ptr<EndpointEntry>& entry, const std::string& id,
                    int32_t code, const std::string& message) {
        if (entry->transport && !id.empty()) {
            (void)entry->transport->send(error_response(id, code, message));
        }
    }

    void handle_endpoint_message(const std::shared_ptr<EndpointEntry>& entry, IoEnvelope&& envelope) {
        envelope.source_endpoint = entry->caps.endpoint_id;
        if (envelope.stamp.wall_ms == 0 && envelope.stamp.monotonic_ms == 0) envelope.stamp = clock->now();

        if (envelope.kind == MessageKind::Response) {
            const std::string key = !envelope.id.empty() ? envelope.id : envelope.correlation_id;
            std::shared_ptr<PendingRequest> pending;
            {
                std::lock_guard<std::mutex> lock(pending_mutex);
                const auto found = pending_requests.find(key);
                if (found != pending_requests.end() && found->second->endpoint_id == entry->caps.endpoint_id) {
                    pending = found->second;
                    pending_requests.erase(found);
                }
            }
            if (pending) {
                {
                    std::lock_guard<std::mutex> lock(pending->mutex);
                    pending->response = std::move(envelope);
                    pending->completed = true;
                }
                pending->cv.notify_all();
                return;
            }
        }

        if (envelope.kind == MessageKind::Request && envelope.method == methods::kNexusPing) {
            IoEnvelope response;
            response.id = envelope.id;
            response.kind = MessageKind::Response;
            response.modality = Modality::Json;
            const auto stamp = clock->now();
            response.payload = Json{{"wall_ms", stamp.wall_ms}, {"monotonic_ms", stamp.monotonic_ms}};
            (void)entry->transport->send(std::move(response));
            return;
        }
        if (envelope.method == methods::kNexusBye) {
            endpoint_disconnected(entry);
            if (entry->transport) entry->transport->close();
            return;
        }

        if (entry->manifest && !manifest_allows(*entry->manifest, envelope.method)) {
            messages_dropped.fetch_add(1, std::memory_order_relaxed);
            send_error(entry, envelope.id, -32003, "method not allowed by manifest");
            return;
        }

        PolicyHook hook;
        {
            std::lock_guard<std::mutex> lock(hooks_mutex);
            hook = policy_hook;
        }
        if (hook) {
            PolicyDecision decision;
            try {
                decision = hook(entry->caps, envelope);
            } catch (...) {
                decision = {false, false, "policy hook threw an exception"};
            }
            if (!decision.allowed) {
                messages_dropped.fetch_add(1, std::memory_order_relaxed);
                send_error(entry, envelope.id, -32003,
                    decision.reason.empty() ? "denied by policy" : decision.reason);
                return;
            }
        }

        if (is_activity_method(envelope.method)) scheduler.notify_activity(envelope.session_id);
        if (envelope.method == methods::kControlCancel) {
            std::string correlation = envelope.correlation_id;
            if (correlation.empty()) {
                if (const auto* payload = std::get_if<Json>(&envelope.payload); payload && payload->is_object()) {
                    correlation = payload->value("correlation_id", std::string{});
                }
            }
            if (!correlation.empty()) trigger_cancellables(correlation);
        }
        route_envelope(std::move(envelope));
    }

    void trigger_cancellables(const std::string& correlation_id) {
        std::vector<std::shared_ptr<std::atomic<bool>>> flags;
        {
            std::lock_guard<std::mutex> lock(cancellation_mutex);
            const auto found = cancellables.find(correlation_id);
            if (found != cancellables.end()) flags = found->second;
        }
        for (const auto& flag : flags) flag->store(true, std::memory_order_release);
    }

    Result<void> route_envelope(IoEnvelope envelope) {
        if (envelope.stamp.wall_ms == 0 && envelope.stamp.monotonic_ms == 0) envelope.stamp = clock->now();
        messages_routed.fetch_add(1, std::memory_order_relaxed);
        std::vector<RouteHandler> local_handlers;
        {
            std::lock_guard<std::mutex> lock(routes_mutex);
            for (const auto& route : routes) {
                if (match_method_pattern(route.pattern, envelope.method)) local_handlers.push_back(route.handler);
            }
        }
        for (const auto& handler : local_handlers) {
            try { handler(envelope); } catch (...) {}
        }

        std::vector<std::shared_ptr<EndpointEntry>> targets;
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex);
            if (!envelope.target_endpoint.empty()) {
                const auto found = endpoints.find(envelope.target_endpoint);
                if (found == endpoints.end()) return Result<void>::failure(NexusStatus::NotFound, "target endpoint not found");
                if (found->second->kind == EndpointKind::McpManifest) {
                    return Result<void>::failure(NexusStatus::UnsupportedCapability, "MCP endpoint does not accept raw envelopes");
                }
                targets.push_back(found->second);
            } else {
                for (const auto& item : endpoints) {
                    const auto& endpoint = item.second;
                    if (endpoint->caps.endpoint_id == envelope.source_endpoint || endpoint->kind == EndpointKind::McpManifest) continue;
                    if (endpoint->caps.matches_subscription(envelope.method)) targets.push_back(endpoint);
                }
            }
        }

        for (const auto& target : targets) {
            if (!target->transport) continue;
            auto sent = target->transport->send(envelope);
            if (!sent) {
                if (sent.status == NexusStatus::BackpressureDropped) messages_dropped.fetch_add(1, std::memory_order_relaxed);
                if (sent.status == NexusStatus::Closed || sent.status == NexusStatus::NotConnected) endpoint_disconnected(target);
                if (!envelope.target_endpoint.empty()) return sent;
            }
        }
        return Result<void>::success();
    }

    bool register_endpoint(const std::shared_ptr<EndpointEntry>& entry, bool install_handlers) {
        if (install_handlers) wire_native(entry);
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex);
            if (!endpoints.emplace(entry->caps.endpoint_id, entry).second) return false;
        }
        bind_clock(entry);
        emit_lifecycle(entry->caps, true);
        return true;
    }

    void schedule_restart(const EndpointManifest& manifest, const std::string& signature,
                          int next_attempt) {
        if (!running.load(std::memory_order_acquire)) return;
        if (!manifest.auto_restart || manifest.transport != ManifestTransportKind::SubprocessStdio) {
            std::lock_guard<std::mutex> lock(manifest_mutex);
            const auto record = manifests.find(manifest.id);
            if (record != manifests.end() && (signature.empty() || record->second.signature == signature))
                record->second.restart_exhausted = true;
            return;
        }
        if (next_attempt > manifest.max_restarts) {
            std::lock_guard<std::mutex> lock(manifest_mutex);
            const auto record = manifests.find(manifest.id);
            if (record != manifests.end() && (signature.empty() || record->second.signature == signature))
                record->second.restart_exhausted = true;
            return;
        }
        const int64_t delay = std::max<int64_t>(50, manifest.restart_backoff_ms);
        {
            std::lock_guard<std::mutex> lock(manifest_mutex);
            const auto record = manifests.find(manifest.id);
            if (!signature.empty() && (record == manifests.end() || record->second.signature != signature)) return;
            if (record != manifests.end()) {
                if (record->second.restart_pending || record->second.restart_exhausted) return;
                record->second.restart_pending = true;
                record->second.restart_count = next_attempt;
            }
        }

        const TimerId timer = scheduler.schedule_after(delay,
            [this, manifest, signature, next_attempt](const ClockEvent&) {
                if (!running.load(std::memory_order_acquire)) return;
                {
                    std::lock_guard<std::mutex> lock(manifest_mutex);
                    const auto record = manifests.find(manifest.id);
                    if (!signature.empty() && (record == manifests.end() || record->second.signature != signature)) return;
                    if (record != manifests.end()) {
                        record->second.restart_pending = false;
                        record->second.restart_timer = 0;
                    }
                }
                const auto attached = attach_manifest_internal(manifest, signature, next_attempt);
                if (!attached) schedule_restart(manifest, signature, next_attempt + 1);
            }, {"restart:" + manifest.id, "", true});

        if (timer != 0) {
            std::lock_guard<std::mutex> lock(manifest_mutex);
            const auto record = manifests.find(manifest.id);
            if (record != manifests.end() && (signature.empty() || record->second.signature == signature))
                record->second.restart_timer = timer;
        }
    }

    void schedule_restart(const std::shared_ptr<EndpointEntry>& entry) {
        if (entry->manifest)
            schedule_restart(*entry->manifest, entry->manifest_signature, entry->restart_count + 1);
    }

    void endpoint_disconnected(const std::shared_ptr<EndpointEntry>& entry) {
        if (entry->detached.exchange(true, std::memory_order_acq_rel)) return;
        bool removed = false;
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex);
            const auto found = endpoints.find(entry->caps.endpoint_id);
            if (found != endpoints.end() && found->second == entry) {
                endpoints.erase(found);
                removed = true;
            }
        }
        cancel_timers(entry);
        wake_pending(entry->caps.endpoint_id, NexusStatus::Closed, "endpoint disconnected");
        if (removed) emit_lifecycle(entry->caps, false);
        if (removed) schedule_restart(entry);
    }

    bool detach_internal(const std::string& endpoint_id) {
        std::shared_ptr<EndpointEntry> entry;
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex);
            const auto found = endpoints.find(endpoint_id);
            if (found == endpoints.end()) return false;
            entry = found->second;
            endpoints.erase(found);
        }
        entry->detached.store(true, std::memory_order_release);
        cancel_timers(entry);
        wake_pending(endpoint_id, NexusStatus::Closed, "endpoint detached");
        if (entry->mcp_client) entry->mcp_client->disconnect();
        if (entry->transport) entry->transport->close();
        emit_lifecycle(entry->caps, false);
        return true;
    }

    bool endpoint_exists(const std::string& endpoint_id) const {
        std::lock_guard<std::mutex> lock(endpoints_mutex);
        return endpoints.count(endpoint_id) != 0;
    }

    ITransport::Ptr make_transport(const EndpointManifest& manifest) {
        if (manifest.transport == ManifestTransportKind::SubprocessStdio) {
            SubprocessTransportConfig config;
            config.command = manifest.command;
            config.args = manifest.args;
            config.working_dir = manifest.working_dir;
            config.env = manifest.env;
            config.framing = manifest.framing;
            config.max_frame_bytes = hub_config.max_frame_bytes;
            return create_subprocess_stdio_transport(config);
        }
        if (manifest.transport == ManifestTransportKind::UnixSocketClient) {
            UnixSocketConfig config;
            config.socket_path = manifest.socket_path;
            config.framing = manifest.framing;
            config.max_frame_bytes = hub_config.max_frame_bytes;
            return create_unix_socket_client(config);
        }
        StdioTransportConfig config;
        config.framing = manifest.framing;
        config.max_frame_bytes = hub_config.max_frame_bytes;
        return create_stdio_transport(config);
    }

    Result<void> attach_manifest_internal(const EndpointManifest& manifest,
                                          const std::string& signature, int restart_count) {
        if (manifest.id.empty()) return Result<void>::failure(NexusStatus::InvalidArgument, "manifest id is empty");
        if (!manifest.enabled) return Result<void>::success();
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex);
            if (endpoints.count(manifest.id))
                return Result<void>::failure(NexusStatus::AlreadyExists,
                    "endpoint already attached: " + manifest.id);
        }
        auto transport = make_transport(manifest);
        if (!transport) return Result<void>::failure(NexusStatus::TransportError, "unable to create endpoint transport");

        auto entry = std::make_shared<EndpointEntry>();
        entry->kind = manifest.protocol == AdapterProtocol::Mcp ? EndpointKind::McpManifest : EndpointKind::NativeManifest;
        entry->transport = transport;
        entry->manifest = manifest;
        entry->manifest_signature = signature;
        entry->restart_count = restart_count;

        if (manifest.protocol == AdapterProtocol::Mcp) {
            McpClientConfig client_config;
            client_config.endpoint_id = manifest.id;
            client_config.request_timeout_ms = hub_config.handshake_timeout_ms;
            client_config.default_risk_tier = manifest.max_risk_tier;
            client_config.root_uris = manifest.root_uris;
            auto client = std::make_shared<McpClientBridge>(transport, client_config);
            std::weak_ptr<EndpointEntry> weak_entry = entry;
            client->set_notification_handler([this, weak_entry](IoEnvelope&& notification) {
                if (const auto locked = weak_entry.lock()) handle_endpoint_message(locked, std::move(notification));
            });
            const auto discovered = client->connect_and_discover();
            if (!discovered) return Result<void>::failure(discovered.status, discovered.error_message);
            entry->caps = discovered.value;
            entry->mcp_client = client;
            if (!register_endpoint(entry, false)) {
                client->disconnect();
                return Result<void>::failure(NexusStatus::AlreadyExists, "endpoint already attached: " + manifest.id);
            }
            if (manifest.auto_restart && manifest.transport == ManifestTransportKind::SubprocessStdio) {
                add_timer(entry, scheduler.schedule_every(100,
                    [this, weak_entry](const ClockEvent&) {
                        if (const auto locked = weak_entry.lock(); locked && locked->mcp_client &&
                            !locked->mcp_client->is_connected()) endpoint_disconnected(locked);
                    }, {"mcp-monitor:" + manifest.id, "", true}));
            }
            return Result<void>::success();
        }

        auto handshake = std::make_shared<HandshakeResult>();
        transport->set_receive_handler([handshake](IoEnvelope&& envelope) {
            std::lock_guard<std::mutex> lock(handshake->mutex);
            if (handshake->done) return;
            handshake->done = true;
            if (envelope.method != methods::kNexusHello || envelope.kind != MessageKind::Request) {
                handshake->error = "first message must be a nexus/hello request";
            } else if (const auto* payload = std::get_if<Json>(&envelope.payload)) {
                auto parsed = capabilities_from_json(*payload);
                if (parsed) {
                    handshake->accepted = true;
                    handshake->request_id = envelope.id;
                    handshake->caps = std::move(parsed.value);
                } else {
                    handshake->error = parsed.error_message;
                }
            } else {
                handshake->error = "nexus/hello payload must be JSON";
            }
            handshake->cv.notify_all();
        });
        transport->set_state_handler([handshake](TransportState state, const std::string& reason) {
            if (state == TransportState::Closed || state == TransportState::Failed) {
                std::lock_guard<std::mutex> lock(handshake->mutex);
                if (!handshake->done) {
                    handshake->done = true;
                    handshake->error = reason.empty() ? "transport closed during handshake" : reason;
                    handshake->cv.notify_all();
                }
            }
        });
        const auto opened = transport->open();
        if (!opened) return opened;
        {
            std::unique_lock<std::mutex> lock(handshake->mutex);
            if (!handshake->cv.wait_for(lock, std::chrono::milliseconds(hub_config.handshake_timeout_ms),
                                        [&] { return handshake->done; })) {
                lock.unlock();
                transport->close();
                return Result<void>::failure(NexusStatus::Timeout, "native adapter handshake timed out");
            }
            if (!handshake->accepted) {
                const auto message = handshake->error;
                lock.unlock();
                transport->close();
                return Result<void>::failure(NexusStatus::ProtocolError, message);
            }
        }
        entry->caps = std::move(handshake->caps);
        entry->caps.endpoint_id = manifest.id;
        wire_native(entry);
        {
            std::lock_guard<std::mutex> lock(endpoints_mutex);
            if (endpoints.count(manifest.id)) {
                transport->close();
                return Result<void>::failure(NexusStatus::AlreadyExists,
                    "endpoint already attached during handshake: " + manifest.id);
            }
            endpoints.emplace(manifest.id, entry);
        }
        bind_clock(entry);
        emit_lifecycle(entry->caps, true);
        if (!handshake->request_id.empty()) {
            IoEnvelope response;
            response.id = handshake->request_id;
            response.kind = MessageKind::Response;
            response.modality = Modality::Json;
            response.payload = Json{{"accepted", true}, {"endpoint_id", manifest.id},
                                   {"server_wall_ms", clock->now_wall_ms()}};
            (void)transport->send(std::move(response));
        }
        return Result<void>::success();
    }

    void accept_live_client(ITransport::Ptr client) {
        if (!running.load(std::memory_order_acquire) || !client) {
            if (client) client->close();
            return;
        }
        const auto id = handshake_sequence.fetch_add(1, std::memory_order_relaxed);
        auto pending = std::make_shared<PendingHandshake>();
        pending->id = id;
        pending->transport = client;
        {
            std::lock_guard<std::mutex> lock(handshake_mutex);
            pending_handshakes.emplace(id, pending);
        }
        pending->timeout_timer = scheduler.schedule_after(hub_config.handshake_timeout_ms,
            [this, id](const ClockEvent&) {
                std::shared_ptr<PendingHandshake> expired;
                {
                    std::lock_guard<std::mutex> lock(handshake_mutex);
                    const auto found = pending_handshakes.find(id);
                    if (found != pending_handshakes.end()) {
                        expired = found->second;
                        pending_handshakes.erase(found);
                    }
                }
                if (expired && expired->transport) expired->transport->close();
            }, {"handshake:" + std::to_string(id), "", true});

        client->set_receive_handler([this, id](IoEnvelope&& envelope) {
            std::shared_ptr<PendingHandshake> pending;
            {
                std::lock_guard<std::mutex> lock(handshake_mutex);
                const auto found = pending_handshakes.find(id);
                if (found == pending_handshakes.end()) return;
                pending = found->second;
                pending_handshakes.erase(found);
            }
            if (pending->timeout_timer != 0) (void)scheduler.cancel(pending->timeout_timer);
            auto reject = [&](int32_t code, const std::string& message) {
                if (envelope.kind == MessageKind::Request && !envelope.id.empty())
                    (void)pending->transport->send(error_response(envelope.id, code, message));
                pending->transport->close();
            };
            if (envelope.kind != MessageKind::Request || envelope.method != methods::kNexusHello) {
                reject(-32600, "first message must be nexus/hello");
                return;
            }
            const auto* payload = std::get_if<Json>(&envelope.payload);
            if (!payload) {
                reject(-32602, "nexus/hello params must be JSON");
                return;
            }
            auto parsed = capabilities_from_json(*payload);
            if (!parsed) {
                reject(-32602, parsed.error_message);
                return;
            }
            if (!hub_config.auth_token.empty() && parsed.value.auth_token != hub_config.auth_token) {
                reject(-32001, "unauthorized: invalid auth_token");
                return;
            }
            if (parsed.value.endpoint_id.empty()) {
                reject(-32602, "nexus/hello missing endpoint_id");
                return;
            }
            auto entry = std::make_shared<EndpointEntry>();
            entry->kind = EndpointKind::NativeManifest;
            entry->caps = std::move(parsed.value);
            entry->transport = pending->transport;
            {
                std::lock_guard<std::mutex> lock(endpoints_mutex);
                if (endpoints.count(entry->caps.endpoint_id)) {
                    reject(-32002, "endpoint_id already connected");
                    return;
                }
                wire_native(entry);
                endpoints.emplace(entry->caps.endpoint_id, entry);
            }
            bind_clock(entry);
            emit_lifecycle(entry->caps, true);
            IoEnvelope response;
            response.id = envelope.id;
            response.kind = MessageKind::Response;
            response.modality = Modality::Json;
            response.payload = Json{{"accepted", true}, {"endpoint_id", entry->caps.endpoint_id},
                                   {"server_wall_ms", clock->now_wall_ms()}};
            (void)entry->transport->send(std::move(response));
        });
        client->set_state_handler([this, id](TransportState state, const std::string&) {
            if (state != TransportState::Closed && state != TransportState::Failed) return;
            std::shared_ptr<PendingHandshake> pending;
            {
                std::lock_guard<std::mutex> lock(handshake_mutex);
                const auto found = pending_handshakes.find(id);
                if (found != pending_handshakes.end()) {
                    pending = found->second;
                    pending_handshakes.erase(found);
                }
            }
            if (pending && pending->timeout_timer != 0) (void)scheduler.cancel(pending->timeout_timer);
        });
        if (!client->open()) {
            std::lock_guard<std::mutex> lock(handshake_mutex);
            pending_handshakes.erase(id);
            (void)scheduler.cancel(pending->timeout_timer);
            client->close();
        }
    }

    Result<size_t> reload() {
        if (hub_config.manifest_dir.empty()) return Result<size_t>::success(0);
        std::error_code error;
        const fs::path directory(hub_config.manifest_dir);
        if (!fs::exists(directory, error) || !fs::is_directory(directory, error)) return Result<size_t>::success(0);

        std::vector<fs::path> files;
        fs::directory_iterator iterator(directory, error), end;
        for (; !error && iterator != end; iterator.increment(error)) {
            if (iterator->is_regular_file(error) && iterator->path().extension() == ".json") files.push_back(iterator->path());
        }
        std::sort(files.begin(), files.end());

        std::unordered_map<std::string, std::pair<EndpointManifest, std::string>> desired;
        for (const auto& file : files) {
            bool ok = false;
            auto text = read_text_file(file, ok);
            if (!ok) continue;
            auto parsed = parse_endpoint_manifest(text);
            if (!parsed || !parsed.value.enabled) continue;
            const auto endpoint_id = parsed.value.id;
            desired[endpoint_id] = {std::move(parsed.value), std::move(text)};
        }

        std::vector<std::string> stale;
        {
            std::lock_guard<std::mutex> lock(manifest_mutex);
            for (const auto& record : manifests) {
                const auto target = desired.find(record.first);
                if (target == desired.end() || target->second.second != record.second.signature) stale.push_back(record.first);
            }
        }
        size_t changes = 0;
        NexusStatus attach_failure = NexusStatus::Ok;
        std::string attach_error;
        for (const auto& id : stale) {
            TimerId restart_timer = 0;
            {
                std::lock_guard<std::mutex> lock(manifest_mutex);
                const auto found = manifests.find(id);
                if (found != manifests.end()) {
                    restart_timer = found->second.restart_timer;
                    manifests.erase(found);
                }
            }
            if (restart_timer != 0) (void)scheduler.cancel(restart_timer);
            if (detach_internal(id)) ++changes;
        }

        for (auto& item : desired) {
            bool should_attach = false;
            const bool already_attached = endpoint_exists(item.first);
            {
                std::lock_guard<std::mutex> lock(manifest_mutex);
                auto found = manifests.find(item.first);
                if (found == manifests.end()) {
                    ManifestRecord record;
                    record.manifest = item.second.first;
                    record.signature = item.second.second;
                    manifests.emplace(item.first, std::move(record));
                    should_attach = !already_attached;
                } else if (found->second.signature == item.second.second) {
                    if (!already_attached && !found->second.restart_pending && !found->second.restart_exhausted &&
                        found->second.restart_count == 0) should_attach = true;
                }
            }
            if (should_attach) {
                const auto attached = attach_manifest_internal(item.second.first, item.second.second, 0);
                if (attached) ++changes;
                else if (attach_failure == NexusStatus::Ok) {
                    attach_failure = attached.status;
                    attach_error = attached.error_message;
                }
            }
        }
        if (attach_failure != NexusStatus::Ok)
            return Result<size_t>::failure(attach_failure, attach_error);
        return Result<size_t>::success(changes);
    }

    IClock::Ptr clock;
    TimerScheduler scheduler;
    NexusHubConfig hub_config;
    std::atomic<bool> running{false};
    bool owns_clock_driver = false;
    TimerId manifest_timer = 0;
    std::shared_ptr<ITransportListener> listener;

    mutable std::mutex endpoints_mutex;
    std::unordered_map<std::string, std::shared_ptr<EndpointEntry>> endpoints;
    std::mutex routes_mutex;
    std::vector<Route> routes;
    SubscriptionId next_route = 1;

    std::mutex pending_mutex;
    std::unordered_map<std::string, std::shared_ptr<PendingRequest>> pending_requests;
    std::atomic<uint64_t> request_sequence{1};

    std::mutex handshake_mutex;
    std::unordered_map<uint64_t, std::shared_ptr<PendingHandshake>> pending_handshakes;
    std::atomic<uint64_t> handshake_sequence{1};

    std::mutex manifest_mutex;
    std::unordered_map<std::string, ManifestRecord> manifests;

    std::mutex cancellation_mutex;
    std::unordered_map<std::string, std::vector<std::shared_ptr<std::atomic<bool>>>> cancellables;
    std::mutex hooks_mutex;
    PolicyHook policy_hook;
    EndpointLifecycleCb lifecycle_callback;

    std::atomic<uint64_t> messages_routed{0};
    std::atomic<uint64_t> messages_dropped{0};
    std::atomic<uint64_t> clock_events_sent{0};
};

NexusHub::NexusHub(IClock::Ptr clock) : impl_(std::make_unique<Impl>(std::move(clock))) {}
NexusHub::~NexusHub() { stop(); }

Result<void> NexusHub::start(const NexusHubConfig& config) {
    if (impl_->running.exchange(true, std::memory_order_acq_rel))
        return Result<void>::failure(NexusStatus::AlreadyExists, "NexusHub already running");
    impl_->hub_config = config;
    if (config.start_clock_driver && !impl_->scheduler.is_running())
        impl_->owns_clock_driver = impl_->scheduler.start();

    if (!config.unix_socket_listen_path.empty()) {
        UnixSocketConfig socket_config;
        socket_config.socket_path = config.unix_socket_listen_path;
        socket_config.framing = config.listener_framing;
        socket_config.max_frame_bytes = config.max_frame_bytes;
        socket_config.unlink_on_bind = true;
        impl_->listener = create_unix_socket_listener(socket_config);
        auto started = impl_->listener->start([this](ITransport::Ptr client) {
            impl_->accept_live_client(std::move(client));
        });
        if (!started) {
            stop();
            return started;
        }
    }

    if (!config.manifest_dir.empty()) {
        (void)reload_manifests();
        if (config.manifest_scan_interval_ms > 0) {
            impl_->manifest_timer = impl_->scheduler.schedule_every(config.manifest_scan_interval_ms,
                [this](const ClockEvent&) {
                    if (impl_->running.load(std::memory_order_acquire)) (void)reload_manifests();
                }, {"nexus.manifest_scan", "", true});
        }
    }
    return Result<void>::success();
}

void NexusHub::stop() {
    if (!impl_->running.exchange(false, std::memory_order_acq_rel)) return;
    if (impl_->listener) {
        impl_->listener->stop();
        impl_->listener.reset();
    }
    if (impl_->owns_clock_driver) {
        impl_->scheduler.stop();
        impl_->owns_clock_driver = false;
    }
    std::vector<std::shared_ptr<Impl::PendingHandshake>> handshakes;
    {
        std::lock_guard<std::mutex> lock(impl_->handshake_mutex);
        for (auto& item : impl_->pending_handshakes) handshakes.push_back(item.second);
        impl_->pending_handshakes.clear();
    }
    for (const auto& pending : handshakes) if (pending->transport) pending->transport->close();

    std::vector<std::shared_ptr<Impl::EndpointEntry>> endpoints;
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        for (auto& item : impl_->endpoints) endpoints.push_back(item.second);
        impl_->endpoints.clear();
    }
    for (const auto& endpoint : endpoints) {
        endpoint->detached.store(true, std::memory_order_release);
        impl_->cancel_timers(endpoint);
        if (endpoint->mcp_client) endpoint->mcp_client->disconnect();
        if (endpoint->transport) endpoint->transport->close();
        impl_->emit_lifecycle(endpoint->caps, false);
    }

    std::vector<std::shared_ptr<Impl::PendingRequest>> requests;
    {
        std::lock_guard<std::mutex> lock(impl_->pending_mutex);
        for (auto& item : impl_->pending_requests) requests.push_back(item.second);
        impl_->pending_requests.clear();
    }
    for (const auto& request : requests) {
        {
            std::lock_guard<std::mutex> lock(request->mutex);
            request->failure = NexusStatus::Closed;
            request->failure_message = "NexusHub stopped";
            request->completed = true;
        }
        request->cv.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->cancellation_mutex);
        for (auto& item : impl_->cancellables)
            for (const auto& flag : item.second) flag->store(true, std::memory_order_release);
        impl_->cancellables.clear();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->manifest_mutex);
        impl_->manifests.clear();
    }
    impl_->scheduler.clear_all();
    impl_->manifest_timer = 0;
}

bool NexusHub::is_running() const noexcept { return impl_->running.load(std::memory_order_acquire); }
IClock::Ptr NexusHub::clock() const noexcept { return impl_->clock; }
TimerScheduler& NexusHub::scheduler() noexcept { return impl_->scheduler; }
void NexusHub::notify_activity(const std::string& session_id) { impl_->scheduler.notify_activity(session_id); }

Result<void> NexusHub::attach_in_process(const EndpointCapabilities& caps, ITransport::Ptr transport) {
    if (caps.endpoint_id.empty()) return Result<void>::failure(NexusStatus::InvalidArgument, "endpoint_id is empty");
    if (!transport) return Result<void>::failure(NexusStatus::InvalidArgument, "transport is null");
    if (!is_running()) return Result<void>::failure(NexusStatus::NotConnected, "NexusHub is not running");
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        if (impl_->endpoints.count(caps.endpoint_id)) return Result<void>::failure(NexusStatus::AlreadyExists, "endpoint already attached");
    }
    auto entry = std::make_shared<Impl::EndpointEntry>();
    entry->kind = Impl::EndpointKind::InProcess;
    entry->caps = caps;
    entry->transport = std::move(transport);
    impl_->wire_native(entry);
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        if (!impl_->endpoints.emplace(caps.endpoint_id, entry).second)
            return Result<void>::failure(NexusStatus::AlreadyExists, "endpoint already attached");
    }
    if (entry->transport->state() != TransportState::Connected) {
        const auto opened = entry->transport->open();
        if (!opened) {
            (void)detach_endpoint(caps.endpoint_id);
            return opened;
        }
    }
    impl_->bind_clock(entry);
    impl_->emit_lifecycle(entry->caps, true);
    return Result<void>::success();
}

Result<void> NexusHub::attach_manifest(const EndpointManifest& manifest) {
    return impl_->attach_manifest_internal(manifest, {}, 0);
}

Result<void> NexusHub::detach_endpoint(const std::string& endpoint_id) {
    std::shared_ptr<Impl::EndpointEntry> entry;
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        const auto found = impl_->endpoints.find(endpoint_id);
        if (found == impl_->endpoints.end()) return Result<void>::failure(NexusStatus::NotFound, "endpoint not found");
        entry = found->second;
        impl_->endpoints.erase(found);
    }
    entry->detached.store(true, std::memory_order_release);
    impl_->cancel_timers(entry);
    impl_->wake_pending(endpoint_id, NexusStatus::Closed, "endpoint detached");
    if (entry->mcp_client) entry->mcp_client->disconnect();
    if (entry->transport) entry->transport->close();
    impl_->emit_lifecycle(entry->caps, false);
    return Result<void>::success();
}

Result<size_t> NexusHub::reload_manifests() { return impl_->reload(); }

std::vector<EndpointCapabilities> NexusHub::list_endpoints() const {
    std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
    std::vector<EndpointCapabilities> result;
    result.reserve(impl_->endpoints.size());
    for (const auto& item : impl_->endpoints) result.push_back(item.second->caps);
    return result;
}

std::optional<EndpointCapabilities> NexusHub::get_endpoint(const std::string& endpoint_id) const {
    std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
    const auto found = impl_->endpoints.find(endpoint_id);
    if (found == impl_->endpoints.end()) return std::nullopt;
    return found->second->caps;
}

std::vector<QualifiedTool> NexusHub::list_all_tools() const {
    std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
    std::vector<QualifiedTool> result;
    for (const auto& item : impl_->endpoints)
        for (const auto& tool : item.second->caps.tools) result.push_back({item.first, tool});
    return result;
}

Result<void> NexusHub::publish(IoEnvelope envelope) {
    return impl_->route_envelope(std::move(envelope));
}

Result<IoEnvelope> NexusHub::request(IoEnvelope request, int64_t timeout_ms) {
    if (request.target_endpoint.empty()) return Result<IoEnvelope>::failure(NexusStatus::InvalidArgument, "request target_endpoint is empty");
    std::shared_ptr<Impl::EndpointEntry> target;
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        const auto found = impl_->endpoints.find(request.target_endpoint);
        if (found != impl_->endpoints.end()) target = found->second;
    }
    if (!target) return Result<IoEnvelope>::failure(NexusStatus::NotFound, "target endpoint not found");
    if (target->kind == Impl::EndpointKind::McpManifest || !target->transport)
        return Result<IoEnvelope>::failure(NexusStatus::UnsupportedCapability, "endpoint does not accept raw requests");
    if (request.id.empty()) request.id = impl_->next_request_id();
    request.kind = MessageKind::Request;
    if (request.stamp.wall_ms == 0 && request.stamp.monotonic_ms == 0) request.stamp = impl_->clock->now();
    const std::string id = request.id;
    auto pending = std::make_shared<Impl::PendingRequest>();
    pending->endpoint_id = request.target_endpoint;
    {
        std::lock_guard<std::mutex> lock(impl_->pending_mutex);
        impl_->pending_requests.emplace(id, pending);
    }
    const auto sent = target->transport->send(std::move(request));
    if (!sent) {
        std::lock_guard<std::mutex> lock(impl_->pending_mutex);
        impl_->pending_requests.erase(id);
        return Result<IoEnvelope>::failure(sent.status, sent.error_message);
    }
    const int64_t wait_ms = timeout_ms > 0 ? timeout_ms : impl_->hub_config.default_request_timeout_ms;
    std::unique_lock<std::mutex> lock(pending->mutex);
    if (!pending->cv.wait_for(lock, std::chrono::milliseconds(wait_ms), [&] { return pending->completed; })) {
        lock.unlock();
        std::lock_guard<std::mutex> map_lock(impl_->pending_mutex);
        impl_->pending_requests.erase(id);
        return Result<IoEnvelope>::failure(NexusStatus::Timeout, "request timed out");
    }
    if (pending->failure != NexusStatus::Ok)
        return Result<IoEnvelope>::failure(pending->failure, pending->failure_message);
    return Result<IoEnvelope>::success(std::move(pending->response));
}

Result<Json> NexusHub::call_tool(const std::string& endpoint_id, const std::string& tool_name,
                                 const Json& arguments, int64_t timeout_ms) {
    std::shared_ptr<Impl::EndpointEntry> endpoint;
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        const auto found = impl_->endpoints.find(endpoint_id);
        if (found != impl_->endpoints.end()) endpoint = found->second;
    }
    if (!endpoint) return Result<Json>::failure(NexusStatus::NotFound, "endpoint not found: " + endpoint_id);
    const auto tool = std::find_if(endpoint->caps.tools.begin(), endpoint->caps.tools.end(),
        [&](const ToolDescriptor& candidate) { return candidate.name == tool_name; });
    if (tool == endpoint->caps.tools.end()) return Result<Json>::failure(NexusStatus::NotFound, "tool not found: " + tool_name);
    if (endpoint->manifest && risk_exceeds(tool->risk_tier, endpoint->manifest->max_risk_tier))
        return Result<Json>::failure(NexusStatus::PermissionDenied, "tool risk exceeds manifest max_risk_tier");
    if (endpoint->mcp_client) return endpoint->mcp_client->call_tool(tool_name, arguments, timeout_ms);

    IoEnvelope request;
    request.target_endpoint = endpoint_id;
    request.source_endpoint = "nexus.host";
    request.modality = Modality::Tool;
    request.method = methods::kToolsCall;
    request.payload = Json{{"name", tool_name}, {"arguments", arguments.is_object() ? arguments : Json::object()}};
    const auto response = this->request(std::move(request), timeout_ms);
    if (!response) return Result<Json>::failure(response.status, response.error_message);
    if (response.value.error) return Result<Json>::failure(NexusStatus::ProtocolError, response.value.error->message);
    if (const auto* payload = std::get_if<Json>(&response.value.payload)) return Result<Json>::success(*payload);
    if (const auto* text = std::get_if<std::string>(&response.value.payload)) return Result<Json>::success(Json(*text));
    return Result<Json>::success(Json::object());
}

SubscriptionId NexusHub::subscribe(const std::string& pattern, RouteHandler handler) {
    if (pattern.empty() || !handler) return 0;
    std::lock_guard<std::mutex> lock(impl_->routes_mutex);
    const auto id = impl_->next_route++;
    impl_->routes.push_back({id, pattern, std::move(handler)});
    return id;
}

void NexusHub::unsubscribe(SubscriptionId id) {
    std::lock_guard<std::mutex> lock(impl_->routes_mutex);
    impl_->routes.erase(std::remove_if(impl_->routes.begin(), impl_->routes.end(),
        [id](const Impl::Route& route) { return route.id == id; }), impl_->routes.end());
}

std::shared_ptr<std::atomic<bool>> NexusHub::register_cancellable(const std::string& correlation_id) {
    auto flag = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lock(impl_->cancellation_mutex);
    impl_->cancellables[correlation_id].push_back(flag);
    return flag;
}

void NexusHub::unregister_cancellable(const std::string& correlation_id) {
    std::lock_guard<std::mutex> lock(impl_->cancellation_mutex);
    impl_->cancellables.erase(correlation_id);
}

Result<void> NexusHub::cancel(const std::string& correlation_id, const std::string& reason) {
    if (correlation_id.empty()) return Result<void>::failure(NexusStatus::InvalidArgument, "correlation_id is empty");
    impl_->trigger_cancellables(correlation_id);
    IoEnvelope envelope;
    envelope.correlation_id = correlation_id;
    envelope.source_endpoint = "nexus.host";
    envelope.kind = MessageKind::Control;
    envelope.modality = Modality::Json;
    envelope.method = methods::kControlCancel;
    envelope.payload = Json{{"correlation_id", correlation_id}, {"reason", reason}};
    return publish(std::move(envelope));
}

void NexusHub::set_policy_hook(PolicyHook hook) {
    std::lock_guard<std::mutex> lock(impl_->hooks_mutex);
    impl_->policy_hook = std::move(hook);
}

void NexusHub::set_endpoint_lifecycle_callback(EndpointLifecycleCb callback) {
    std::lock_guard<std::mutex> lock(impl_->hooks_mutex);
    impl_->lifecycle_callback = std::move(callback);
}

NexusStats NexusHub::stats() const {
    NexusStats stats;
    {
        std::lock_guard<std::mutex> lock(impl_->endpoints_mutex);
        stats.connected_endpoints = impl_->endpoints.size();
    }
    stats.active_timers = impl_->scheduler.active_timer_count();
    stats.messages_routed = impl_->messages_routed.load(std::memory_order_relaxed);
    stats.messages_dropped = impl_->messages_dropped.load(std::memory_order_relaxed);
    stats.clock_events_sent = impl_->clock_events_sent.load(std::memory_order_relaxed);
    return stats;
}

} // namespace simulacrum::nexus
