#include "agent/app/agent_config.hpp"
#include "agent/pipeline/nexus_bridge.hpp"
#include "cognitive/tool_registry/tool_registry.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum;
using namespace simulacrum::agent;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void test_agent_config_nexus_block() {
    const auto cfg = parse_agent_config(R"({
      "agent": {
        "paths": {"nexus": "config/custom_nexus.json"},
        "nexus": {"enabled": true, "max_pending_turns": 8, "tui_clock_interval_ms": 150}
      }
    })");
    require(cfg.nexus.enabled, "nexus.enabled parsed");
    require(cfg.nexus.config_path == "config/custom_nexus.json", "paths.nexus parsed");
    require(cfg.nexus.max_pending_turns == 8, "queue depth parsed");
    require(cfg.nexus.tui_clock_interval_ms == 150, "TUI tick parsed");
}

void test_dispatcher_serial_busy_cancel_and_sync() {
    nexus::NexusHub hub;
    nexus::NexusHubConfig hub_config;
    hub_config.manifest_dir.clear();
    hub_config.start_clock_driver = false;
    require(hub.start(hub_config).ok(), "hub starts");

    std::atomic<int> active{0};
    std::atomic<int> maximum{0};
    std::atomic<bool> entered{false};
    NexusTurnDispatcher dispatcher(&hub,
        [&](const std::string& input, ui::InferenceStats& stats,
            const ui::GenerationCallbacks& callbacks) {
            const int now = active.fetch_add(1) + 1;
            int seen = maximum.load();
            while (now > seen && !maximum.compare_exchange_weak(seen, now)) {}
            std::string result = "reply:" + input;
            if (input == "slow") {
                entered.store(true, std::memory_order_release);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while ((!callbacks.abort_signal || !callbacks.abort_signal->load(std::memory_order_acquire)) &&
                       std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                if (callbacks.abort_signal && callbacks.abort_signal->load(std::memory_order_acquire))
                    result.clear();
            }
            if (callbacks.on_token && !result.empty()) callbacks.on_token(result);
            stats.gen_tokens = 2;
            active.fetch_sub(1);
            return result;
        }, 1);
    dispatcher.start();
    hub.subscribe(nexus::methods::kChatInput,
        [&](const nexus::IoEnvelope& envelope) { (void)dispatcher.enqueue_envelope(envelope); });

    auto pair = nexus::create_in_process_transport_pair({64, true});
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<nexus::IoEnvelope> received;
    pair.endpoint_side->set_receive_handler([&](nexus::IoEnvelope&& envelope) {
        std::lock_guard<std::mutex> lock(mutex);
        received.push_back(std::move(envelope));
        cv.notify_all();
    });
    require(pair.endpoint_side->open().ok(), "endpoint transport opens");
    nexus::EndpointCapabilities caps;
    caps.endpoint_id = "test.client";
    caps.roles = {nexus::EndpointRole::UserIo};
    caps.event_subscriptions = {"chat/*"};
    require(hub.attach_in_process(caps, pair.host_side).ok(), "endpoint attaches");

    auto send_input = [&](const std::string& id, const std::string& correlation, const std::string& text) {
        nexus::IoEnvelope envelope;
        envelope.id = id;
        envelope.correlation_id = correlation;
        envelope.kind = nexus::MessageKind::Request;
        envelope.modality = nexus::Modality::Text;
        envelope.method = nexus::methods::kChatInput;
        envelope.payload = text;
        return pair.endpoint_side->send(std::move(envelope));
    };
    require(send_input("r1", "c1", "slow").ok(), "send running request");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!entered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    require(entered.load(), "slow request entered dispatcher");
    require(send_input("r2", "c2", "queued").ok(), "send queued request");
    require(send_input("r3", "c3", "overflow").ok(), "send overflow request");

    {
        std::unique_lock<std::mutex> lock(mutex);
        require(cv.wait_for(lock, std::chrono::seconds(2), [&] {
            for (const auto& envelope : received)
                if (envelope.id == "r3" && envelope.is_error() && envelope.error->code == -32004) return true;
            return false;
        }), "queue overflow produces structured Busy response");
    }

    nexus::IoEnvelope cancel;
    cancel.correlation_id = "c1";
    cancel.kind = nexus::MessageKind::Control;
    cancel.method = nexus::methods::kControlCancel;
    require(pair.endpoint_side->send(std::move(cancel)).ok(), "control/cancel accepted");
    {
        std::unique_lock<std::mutex> lock(mutex);
        require(cv.wait_for(lock, std::chrono::seconds(3), [&] {
            bool cancelled = false;
            bool queued_done = false;
            for (const auto& envelope : received) {
                if (envelope.kind != nexus::MessageKind::Response) continue;
                const auto* json = std::get_if<nexus::Json>(&envelope.payload);
                if (!json) continue;
                if (envelope.id == "r1") cancelled = json->value("cancelled", false);
                if (envelope.id == "r2") queued_done = json->value("text", std::string{}) == "reply:queued";
            }
            return cancelled && queued_done;
        }), "cancel stops active generation and queued turn proceeds");
    }

    ui::InferenceStats stats{};
    require(dispatcher.submit_sync("from-tui", stats, {}) == "reply:from-tui", "sync TUI submission works");
    require(maximum.load() == 1, "dispatcher never runs two turns concurrently");
    dispatcher.stop();
    hub.stop();
}

void test_tool_bridge_lifecycle_risk_and_collision() {
    nexus::NexusHub hub;
    nexus::NexusHubConfig config;
    config.manifest_dir.clear();
    config.start_clock_driver = false;
    require(hub.start(config).ok(), "hub starts");

    cognitive::ToolRegistry registry;
    registry.register_builtin_workspace_tools();
    require(registry.register_tool({"nexus.ep.protected", "protected", "", cognitive::ToolRiskTier::ReadOnly, 64,
        [](const std::string&, const std::string&) { return cognitive::ToolResult{true, "original", {}, false}; }}),
        "preexisting collision tool registered");

    NexusToolBridge bridge(&hub, &registry);
    hub.set_endpoint_lifecycle_callback([&](const nexus::EndpointCapabilities& caps, bool attached) {
        bridge.on_endpoint_lifecycle(caps, attached);
    });
    auto pair = nexus::create_in_process_transport_pair({32, false});
    pair.endpoint_side->set_receive_handler([&](nexus::IoEnvelope&& envelope) {
        if (envelope.kind != nexus::MessageKind::Request || envelope.method != nexus::methods::kToolsCall) return;
        const auto* payload = std::get_if<nexus::Json>(&envelope.payload);
        if (!payload) return;
        nexus::IoEnvelope response;
        response.id = envelope.id;
        response.kind = nexus::MessageKind::Response;
        response.modality = nexus::Modality::Json;
        response.payload = nexus::Json{{"tool", payload->value("name", "")},
                                       {"args", payload->value("arguments", nexus::Json::object())}};
        (void)pair.endpoint_side->send(std::move(response));
    });
    require(pair.endpoint_side->open().ok(), "endpoint opens");
    nexus::EndpointCapabilities caps;
    caps.endpoint_id = "ep";
    caps.roles = {nexus::EndpointRole::ToolProvider};
    caps.tools = {
        {"read", "read", nexus::Json::object(), nexus::RiskTier::ReadOnly},
        {"write", "write", nexus::Json::object(), nexus::RiskTier::WorkspaceWrite},
        {"exec", "exec", nexus::Json::object(), nexus::RiskTier::SideEffectExec},
        {"priv", "privileged", nexus::Json::object(), nexus::RiskTier::Privileged},
        {"protected", "collision", nexus::Json::object(), nexus::RiskTier::ReadOnly}
    };
    require(hub.attach_in_process(caps, pair.host_side).ok(), "tool endpoint attaches");

    require(registry.get_spec("nexus.ep.read")->risk_tier == cognitive::ToolRiskTier::ReadOnly, "read tier exact");
    require(registry.get_spec("nexus.ep.write")->risk_tier == cognitive::ToolRiskTier::WorkspaceWrite, "write tier exact");
    require(registry.get_spec("nexus.ep.exec")->risk_tier == cognitive::ToolRiskTier::SideEffectExec, "exec tier exact");
    require(registry.get_spec("nexus.ep.priv")->risk_tier == cognitive::ToolRiskTier::Privileged, "privileged tier exact");
    cognitive::ToolPolicy permissive;
    permissive.allow_workspace_write_auto = true;
    permissive.allow_side_effect_auto = true;
    require(registry.requires_approval("nexus.ep.priv", permissive), "Privileged always requires approval");
    require(registry.execute("nexus.ep.read", R"({"value":1})", ".").ok, "tool routes through NexusHub");
    require(registry.execute("nexus.ep.protected", "", ".").output == "original", "collision cannot overwrite existing tool");

    require(hub.detach_endpoint("ep").ok(), "endpoint detaches");
    require(!registry.find("nexus.ep.read"), "owned dynamic tool removed");
    require(registry.find("nexus.ep.protected") != nullptr, "collision tool retained");
    require(registry.find("fs_read") != nullptr, "builtin tool retained");
    hub.stop();
}

void test_manual_clock_idle_watch() {
    auto clock = std::make_shared<nexus::ManualClock>(1700000000000LL, 0, 0);
    nexus::NexusHub hub(clock);
    nexus::NexusHubConfig config;
    config.manifest_dir.clear();
    config.start_clock_driver = false;
    require(hub.start(config).ok(), "manual-clock hub starts");

    int idle_events = 0;
    int resumed_events = 0;
    (void)hub.scheduler().watch_idle({"test.idle", "agent", 60000, false}, [&](const nexus::ClockEvent& event) {
        if (event.kind == nexus::ClockEventKind::IdleReached) ++idle_events;
        if (event.kind == nexus::ClockEventKind::ActivityResumed) ++resumed_events;
    });
    clock->advance_ms(30000);
    hub.notify_activity("agent");
    clock->advance_ms(59000);
    (void)hub.scheduler().poll_due();
    require(idle_events == 0, "activity resets idle threshold");
    clock->advance_ms(1000);
    (void)hub.scheduler().poll_due();
    require(idle_events == 1, "manual clock fires at threshold");
    hub.notify_activity("agent");
    require(resumed_events == 1, "activity resumed event delivered");
    hub.stop();
}

void test_chat_agent_accepts_preinitialize_clock() {
    ChatAgent agent;
    auto clock = std::make_shared<nexus::ManualClock>(1700000000000LL, 0, 0);
    agent.set_clock(clock);
    require(agent.clock() == clock, "injected clock is retained before initialize");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"AgentConfig parses Nexus options", test_agent_config_nexus_block},
        {"Turn dispatcher serial lane, busy response and cancellation", test_dispatcher_serial_busy_cancel_and_sync},
        {"Nexus tool lifecycle, risk mapping and collision handling", test_tool_bridge_lifecycle_risk_and_collision},
        {"ManualClock deterministic idle watch", test_manual_clock_idle_watch},
        {"ChatAgent pre-initialize clock injection", test_chat_agent_accepts_preinitialize_clock}
    };
    int failures = 0;
    for (const auto& test : tests) {
        try {
            test.second();
            std::cout << "[PASS] " << test.first << '\n';
        } catch (const std::exception& error) {
            std::cout << "[FAIL] " << test.first << " -> " << error.what() << '\n';
            ++failures;
        }
    }
    std::cout << tests.size() - static_cast<size_t>(failures) << " PASS, " << failures << " FAIL\n";
    return failures == 0 ? 0 : 1;
}
