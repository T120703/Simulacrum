// Unit test action-executor: policy, confirmation, resolver, intent trigger, program guard, dan config JSON.
#include "action-executor/action_config.hpp"
#include "action-executor/action_executor.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace simulacrum::intent;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

void test_function_and_resolver() {
    ActionExecutor exec;
    exec.set_arg_resolver([](const std::string& tpl, const SystemState& s) {
        if (tpl == "{target_file}") return s.get_string("code.file", "unknown.cpp");
        return tpl;
    });

    int calls = 0;
    exec.register_function("run_lint", [&](const FunctionCallContext& ctx) {
        ++calls;
        FunctionCallOutput out;
        out.output = "0 error pada " + (ctx.args.empty() ? "?" : ctx.args[0]);
        out.state_updates["lint.severity"] = "clean";
        return out;
    });

    ActionDefinition def;
    def.name = "lint_check";
    def.kind = ActionKind::Function;
    def.target = "run_lint";
    def.args = {"{target_file}"};
    def.policy = ExecutionPolicy::Auto;
    def.output_state_key = "tool.lint.output";
    def.condition = [](const SystemState& s) { return s.get_string("mode") == "debug"; };
    exec.register_action(def);

    SystemState s;
    s.set("mode", "debug");
    s.set("code.file", "main.cpp");
    auto batch = exec.execute(s);

    require(calls == 1, "fungsi terpanggil otomatis");
    require(batch.results.size() == 1 && batch.results[0].ok(), "status success");
    require(batch.state.get_string("tool.lint.output") == "0 error pada main.cpp", "output ke state");
    require(batch.state.get_string("lint.severity") == "clean", "state_updates diterapkan");
}

void test_two_phase_confirmation() {
    ActionExecutor exec;
    int calls = 0;
    exec.register_function("delete_cache", [&](const FunctionCallContext& ctx) {
        ++calls;
        return FunctionCallOutput{true, 0,
            "cache dihapus: " + (ctx.args.empty() ? "" : ctx.args[0]), "", {}};
    });

    ActionDefinition def;
    def.name = "clear_cache";
    def.kind = ActionKind::Function;
    def.target = "delete_cache";
    def.args = {"{state.cache_dir|/tmp/cache}"};
    def.policy = ExecutionPolicy::RequireConfirmation;
    def.output_state_key = "cache.result";
    def.condition = [](const SystemState& s) { return s.get_bool("want_clear"); };
    exec.register_action(def);

    SystemState s;
    s.set("want_clear", true);
    s.set("cache_dir", "/tmp/sim_cache");
    auto pending_batch = exec.execute(s);

    require(calls == 0, "pending tidak langsung eksekusi");
    require(pending_batch.has_pending() && pending_batch.pending.size() == 1, "pending tersimpan");
    require(pending_batch.results[0].is_pending(), "status pending");
    require(pending_batch.pending[0].resolved_args[0] == "/tmp/sim_cache", "arg resolver bawaan");

    const std::string id = pending_batch.pending[0].request_id;
    auto confirmed = exec.confirm(id, &pending_batch.state);
    require(calls == 1 && confirmed.ok(), "confirm menjalankan aksi");
    require(pending_batch.state.get_string("cache.result") == "cache dihapus: /tmp/sim_cache", "hasil confirm ke state");

    auto reject_batch = exec.execute(s);
    require(reject_batch.has_pending(), "pending kedua terbentuk");
    auto rejected = exec.reject(reject_batch.pending[0].request_id, "user menolak");
    require(rejected.status == ActionStatus::Rejected && calls == 1, "reject membatalkan aksi");
}

void test_confirmation_handler_and_deny() {
    ActionExecutor exec;
    int runs = 0;
    exec.register_function("ping", [&](const FunctionCallContext&) {
        ++runs;
        return FunctionCallOutput{true, 0, "pong", "", {}};
    });

    auto make_action = [](const std::string& name, ExecutionPolicy policy) {
        ActionDefinition d;
        d.name = name;
        d.kind = ActionKind::Function;
        d.target = "ping";
        d.policy = policy;
        d.condition = [](const SystemState&) { return true; };
        return d;
    };

    exec.register_action(make_action("approve", ExecutionPolicy::RequireConfirmation));
    exec.register_action(make_action("defer", ExecutionPolicy::RequireConfirmation));
    exec.register_action(make_action("reject", ExecutionPolicy::RequireConfirmation));
    exec.register_action(make_action("deny", ExecutionPolicy::Deny));

    exec.set_confirmation_handler([](const PendingAction& request) {
        if (request.action_name == "approve") return ConfirmationDecision::Approve;
        if (request.action_name == "reject") return ConfirmationDecision::Reject;
        return ConfirmationDecision::Defer;
    });

    auto batch = exec.execute(SystemState{});
    require(runs == 1, "hanya approve berjalan langsung");
    require(batch.pending.size() == 1 && batch.pending[0].action_name == "defer", "defer tetap pending");

    auto status_of = [&](const std::string& name) {
        for (const auto& result : batch.results) if (result.action_name == name) return result.status;
        return ActionStatus::NotFound;
    };
    require(status_of("deny") == ActionStatus::Denied, "policy Deny");
    require(status_of("reject") == ActionStatus::Rejected, "policy reject");
}

void test_intent_result_trigger() {
    ActionExecutor exec;
    exec.register_function("fetch_rag", [](const FunctionCallContext& ctx) {
        return FunctionCallOutput{true, 0,
            "docs_for_" + ctx.state.get_string("rag.role_filter"), "", {}};
    });

    ActionDefinition def;
    def.name = "rag_lookup";
    def.kind = ActionKind::Function;
    def.target = "fetch_rag";
    def.policy = ExecutionPolicy::Auto;
    def.output_state_key = "rag.docs";
    def.trigger.conditions = {
        TriggerCondition{"domain.rag", StateOp::Active, "", ConditionSource::Intent, 0.5f}
    };
    exec.register_action(def);

    IntentResult result;
    IntentMatch match;
    match.key = "domain.rag";
    match.score = 0.82f;
    match.accepted = true;
    result.matches.push_back(match);
    result.state.set("rag.role_filter", "user");

    auto batch = exec.execute(result);
    require(batch.results.size() == 1 && batch.results[0].ok(), "trigger intent aktif");
    require(batch.state.get_string("rag.docs") == "docs_for_user", "output rag masuk state");
}

#ifndef _WIN32
void test_program_guard_and_timeout() {
    {
        ActionExecutor exec;
        ActionDefinition action;
        action.name = "echo_test";
        action.kind = ActionKind::Program;
        action.target = "echo";
        action.args = {"halo"};
        action.policy = ExecutionPolicy::Auto;
        exec.register_action(action);
        SystemState s;
        require(exec.run_action("echo_test", s).status == ActionStatus::Blocked,
                "master switch eksternal");
    }

    ExecutorConfig cfg;
    cfg.allow_external_programs = true;
    cfg.allowed_programs = {"echo", "sleep"};
    cfg.default_program_policy = ExecutionPolicy::RequireConfirmation;
    ActionExecutor exec(cfg);

    ActionDefinition echo;
    echo.name = "safe_echo";
    echo.kind = ActionKind::Program;
    echo.target = "echo";
    echo.args = {"{state.msg}"};
    echo.output_state_key = "echo.out";
    echo.condition = [](const SystemState& s) { return s.has("msg"); };
    exec.register_action(echo);

    ActionDefinition blocked;
    blocked.name = "blocked";
    blocked.kind = ActionKind::Program;
    blocked.target = "uname";
    blocked.policy = ExecutionPolicy::Auto;
    exec.register_action(blocked);

    SystemState s;
    require(exec.run_action("blocked", s).status == ActionStatus::Blocked, "allowlist");
    s.set("msg", "halo; echo INJECTED && whoami");
    auto batch = exec.execute(s);
    require(batch.has_pending(), "program menunggu konfirmasi");
    auto confirmed = exec.confirm(batch.pending[0].request_id, &batch.state);
    require(confirmed.ok(), "echo aman setelah confirm");
    require(batch.state.get_string("echo.out") == "halo; echo INJECTED && whoami", "anti shell injection");

    ActionDefinition slow;
    slow.name = "slow";
    slow.kind = ActionKind::Program;
    slow.target = "sleep";
    slow.args = {"5"};
    slow.policy = ExecutionPolicy::Auto;
    slow.timeout_ms = 120;
    exec.register_action(slow);
    require(exec.run_action("slow", s).status == ActionStatus::TimedOut, "timeout");
}
#endif

void test_action_config() {
    const char* document = R"JSON({
      "version": 5,
      "phase_1_classify": { "intents": [ { "key": "domain.code", "examples": ["debug bug"] } ] },
      "phase_5_actions": {
        "enabled": true,
        "default_function_policy": "auto",
        "actions": [
          { "name": "analyze", "kind": "function", "target": "fn_analyze",
            "args": ["{state.file|main.cpp}"], "output_state_key": "tool.out",
            "conditions": [ { "source": "intent", "key": "domain.code", "op": "active", "min_score": 0.6 } ] }
        ]
      }
    })JSON";

    auto defs = parse_definitions(document, {.allow_extension_phases = true});
    auto cfg = parse_actions_config_from_document(document, &defs);
    require(cfg.configured && cfg.actions.size() == 1, "parse phase_5_actions");

    ActionExecutor exec;
    configure_executor_from_config(exec, cfg);
    exec.register_function("fn_analyze", [](const FunctionCallContext& ctx) {
        return FunctionCallOutput{true, 0, "ok:" + ctx.args[0], "", {}};
    });

    IntentResult intent;
    IntentMatch match;
    match.key = "domain.code";
    match.score = 0.85f;
    match.accepted = true;
    intent.matches.push_back(match);
    intent.state.set("file", "engine.cpp");

    auto batch = exec.execute(intent);
    require(batch.results.size() == 1 && batch.results[0].ok(), "eksekusi dari config");
    require(batch.state.get_string("tool.out") == "ok:engine.cpp", "output config ke state");

    try {
        parse_actions_phase_json(R"({"default_program_policy":"inherit"})", &defs);
        require(false, "default policy inherit ditolak");
    } catch (const std::exception&) {}
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"function + ArgResolver", test_function_and_resolver},
        {"two-phase confirmation", test_two_phase_confirmation},
        {"confirmation handler + Deny", test_confirmation_handler_and_deny},
        {"IntentResult trigger", test_intent_result_trigger},
#ifndef _WIN32
        {"program guard + timeout", test_program_guard_and_timeout},
#endif
        {"action config JSON v5", test_action_config}
    };

    int failed = 0;
    std::cout << "=== ACTION-EXECUTOR TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
